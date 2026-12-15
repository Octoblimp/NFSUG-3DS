// model3d -- .nfsc scene models (TASKS.md #93). See model3d.h.
//
// New for NFSUG-3DS, following NFSU2-3DS's model3d.c front-end room path: the same file format,
// the same scene.v.pica uniforms, the same material rules (an opaque pass, then a blended pass;
// punch-through cut at alpha 0x40; a blended batch that writes no depth cut at alpha 0, which
// changes no pixel since every blend weights by source alpha) and the same "texture x vertex
// colour x 2" combiner. The x2 is retail's: FrontB's baked colours sit at 0x80 for "lit", which
// the GameCube's TEV and the PC's MODULATE2X both double.
//
// The lit path (#93 stage 2) is NFSU2-3DS's in-world car light cut down to its diffuse half:
// shUpdate, shLight and lightFrame below are copied from NFSU2-3DS model3d.c (its
// Irradiance::UpdateCoeffs, UpdateByDirectionalLight and carLightFrame), checked against UG1's
// Speed.elf, whose Irradiance code has the same constants (0x8028153c..) and the same shape.
// model3d_light_fe is new: UG1's elSetupLights differs from UG2's in its rig and in the exposure
// it applies to the lights' sum.
//
// #93 stage 3 adds the rest of ps_Model mode 7 (Speed.elf 0x8000f274) as two more additive passes
// over the diffuse one, each its own vertex program with no branch (NFSU2-3DS #309 hung the
// 3DS on a branch): carspec.v.pica's specular, 4 tex.a CLR0.a CLR1, and carenv.v.pica's reflection,
// 4 tex.a CLR0.a env lerp(K1, K0, CLR1.a), on the batches whose strip flags have 0x100 when there
// is an env map (model3d_set_car_env). The combiner layouts and model3d_tex_unit_off are
// NFSU2-3DS model3d.c's drawGloss/drawEnv ones, with UG1's terms.
#include "model3d.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbglog.h"
#include "display.h"
#include "lightmat.h"
#include "shaders.h"

#define NFSC_VERSION 3
#define NFSC_HEADER 0x40
#define NFSC_TEXENTRY 16
#define NFSC_BATCH 16
#define NFSC_VERTEX 32

#define MAT_BLEND(m) ((m) & 3)
#define MAT_USAGE(m) (((m) >> 2) & 3)
#define MAT_DEPTH(m) (((m) >> 4) & 1)
#define MAT_ORDER(m) (((m) >> 5) & 7)
#define MAT_BLEND_OPAQUE 0
#define MAT_BLEND_ADDITIVE 2
#define MAT_USAGE_PUNCHTHROUGH 1

typedef struct {
	u32 firstIndex, indexCount;
	s32 tex;
	u32 flags;
	u8 mat;    // a lit model's: its light material's lightmat index
	bool env;  // a lit model's: its strip flags have 0x100, the reflection's (car_pack.py)
	bool specAdds, envAdds;  // a lit model's: whether those layers add anything (matAdds)
	// NFSUG-3DS: the caller's tag (model3d_load_mem_tagged; 0 none) and the texture
	// model3d_set_tag_texture put in place of the batch's own (NULL: its own).
	u8 tag;
	const C3D_Tex* over;
} Batch;

struct Model3D {
	int numTex, numBatches, numVerts, numIndices;
	C3D_Tex* tex;
	u8* own;       // NFSUG-3DS: 0 for a texture borrowed from another model (model3d_load_mem_shared)
	u32* hash;     // each texture's name hash (model3d_texture)
	u16* mat;
	Batch* batches;
	void* verts;   // linear
	void* drawVerts;  // NFSUG-3DS (#104): model3d_use_pool's pool, drawn instead of verts; NULL none
	u16* indices;  // linear
	int missing;
	bool anyBlended;
	bool lit;
	// NFSUG-3DS: texture animations (model3d_set_tex_anims). animOf[i]: 0, or 1 + the animation
	// texture i is a frame of; animPos[i] its frame number; animTex[i * TEXANIM_FRAMES + j] the
	// texture holding frame j (-1: not in this model). NULL when no texture is animated.
	u8* animOf;
	u8* animPos;
	s16* animTex;
};

#define TEXANIM_MAX 64
#define TEXANIM_FRAMES 16
typedef struct {
	u32 frame[TEXANIM_FRAMES];
	u8 n, fps, timebase;
} TexAnim;
static TexAnim s_anim[TEXANIM_MAX];
static int s_nanim;
static u8 s_animCur[TEXANIM_MAX]; // each animation's frame f, set by model3d_begin

static shaderProgram_s s_prog;
static int s_uMvp, s_uShade, s_uUvoff, s_uPosoff;
static bool s_ready;

// NFSUG-3DS (#56): the wet road. wetroad.v.pica; model3d_set_wet's reflection picture and its
// clip-to-texture scale and offset; a batch flagged BATCH_WET_ROAD (tools/track_pack.py
// ROAD_FLAG) is drawn with them while it is set.
#define BATCH_WET_ROAD 0x80000000u
static shaderProgram_s s_wetProg;
static int s_wMvp = -1, s_wPosoff = -1, s_wWet = -1;
static bool s_wetReady;
static C3D_Tex* s_wetTex;
static float s_wetST[4];
static C3D_Mtx s_wetMvp;
static u32 s_wetDrawn; // wet batches drawn since model3d_wet_take
// NFSUG-3DS (#100, HEADLIGHTS): headlight.v.pica; model3d_set_headlight's beam (a copy of the
// texture in projection mode), its texture rows and colour.
static shaderProgram_s s_hlProg;
static int s_hMvp = -1, s_hPosoff = -1, s_hRows = -1, s_hFade = -1;
static bool s_hlReady, s_hlOn;
static C3D_Tex s_hlTex;
static float s_hlRows[3][4];
static float s_hlFade[3];
static u32 s_hlColor;
static u32 s_hlDrawn; // batches lit since model3d_headlight_take
// model3d_clear's quad (clip space: x y z, colour, uv).
static float* s_clearQuad;

// The lit path's three programs: carsh.v.pica (the diffuse, CLR0), carspec.v.pica (the specular,
// CLR1) and carenv.v.pica (the reflection). They declare the same uniforms in the same order, so
// one set of locations serves all three (model3d_init checks it).
enum { LAYER_BASE, LAYER_SPEC, LAYER_ENV, LAYER_COUNT };
static shaderProgram_s s_carProg[LAYER_COUNT];
static int s_cMvp, s_cSh, s_cEye, s_cMatD0, s_cMatD1, s_cMatS0, s_cMatS1, s_cEnvm;
static bool s_carReady;    // carsh: the car is drawn
static bool s_shineReady;  // carspec and carenv: with its specular and reflection

// model3d_set_car_env's: the sphere map and the view's rotation (its right, up and back in the
// world, as rows).
static const C3D_Tex* s_envTex;
static float s_viewRot[3][3];

// The program bound now, so model3d_draw and model3d_draw_lit rebind only on a change.
enum { BOUND_NONE, BOUND_SCENE, BOUND_CAR, BOUND_WET = 16, BOUND_HEADLIGHT };  // the car's are BOUND_CAR + its layer
static int s_bound = BOUND_NONE;
static int s_boundMat = -1;

static void mlog(const char* fmt, ...) {
	char b[300];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("model3d: ", b);
}

// NFSUG-3DS (PORT, performance): citro3d marks its alpha test, blend, depth and texture state
// dirty on every set, equal or not, and each draw then sends all of it again. These keep the last
// value set here and skip a set that changes nothing. Code outside model3d.c may change the same
// state between calls, so every exported draw entry forgets them (sc_forget).
static struct {
	u32 at, ab, dt;      // 0: unknown
	const C3D_Tex* tex0; // NULL: unknown
} s_sc;
// NFSUG-3DS (PORT, performance): what the lit path sends, for the race scene's frame log.
static Model3DStats s_stats;
void model3d_stats_take(Model3DStats* out) {
	*out = s_stats;
	memset(&s_stats, 0, sizeof(s_stats));
}

void model3d_stats_peek(Model3DStats* out) {
	*out = s_stats;
}

static inline void sc_forget(void) {
	s_sc.at = s_sc.ab = s_sc.dt = 0;
	s_sc.tex0 = NULL;
}
static inline void sc_alpha_test(bool on, GPU_TESTFUNC f, int ref) {
	const u32 k = 0x80000000u | (u32)on | ((u32)f << 1) | ((u32)(ref & 0xff) << 8);
	if (k == s_sc.at)
		return;
	s_sc.at = k;
	C3D_AlphaTest(on, f, ref);
}
static inline void sc_alpha_blend(GPU_BLENDEQUATION ce, GPU_BLENDEQUATION ae, GPU_BLENDFACTOR cs,
	GPU_BLENDFACTOR cd, GPU_BLENDFACTOR as, GPU_BLENDFACTOR ad) {
	const u32 k = 0x80000000u | (u32)ce | ((u32)ae << 3) | ((u32)cs << 6) | ((u32)cd << 10) | ((u32)as << 14) |
	              ((u32)ad << 18);
	if (k == s_sc.ab)
		return;
	s_sc.ab = k;
	C3D_AlphaBlend(ce, ae, cs, cd, as, ad);
}
static inline void sc_depth_test(bool on, GPU_TESTFUNC f, GPU_WRITEMASK w) {
	const u32 k = 0x80000000u | (u32)on | ((u32)f << 1) | ((u32)w << 4);
	if (k == s_sc.dt)
		return;
	s_sc.dt = k;
	C3D_DepthTest(on, f, w);
}
static inline void sc_tex0(C3D_Tex* t) {
	if (t && t == s_sc.tex0)
		return;
	s_sc.tex0 = t;
	C3D_TexBind(0, t);
}

bool model3d_init(void) {
	if (s_ready)
		return true;
	// The shared blob (shaders.h): switching among these programs uploads no code.
	DVLE_s* scene = shaders_get(SHADER_SCENE);
	if (!scene)
		return false;
	shaderProgramInit(&s_prog);
	shaderProgramSetVsh(&s_prog, scene);
	s_uMvp = shaderInstanceGetUniformLocation(s_prog.vertexShader, "mvp");
	s_uShade = shaderInstanceGetUniformLocation(s_prog.vertexShader, "shade");
	s_uUvoff = shaderInstanceGetUniformLocation(s_prog.vertexShader, "uvoff");
	s_uPosoff = shaderInstanceGetUniformLocation(s_prog.vertexShader, "posoff");
	s_ready = true;
	DVLE_s* wet = shaders_get(SHADER_WETROAD);
	if (wet) {
		shaderProgramInit(&s_wetProg);
		shaderProgramSetVsh(&s_wetProg, wet);
		s_wMvp = shaderInstanceGetUniformLocation(s_wetProg.vertexShader, "mvp");
		s_wPosoff = shaderInstanceGetUniformLocation(s_wetProg.vertexShader, "posoff");
		s_wWet = shaderInstanceGetUniformLocation(s_wetProg.vertexShader, "wet");
		s_wetReady = s_wMvp >= 0 && s_wWet >= 0;
	}
	if (!s_wetReady)
		mlog("no wetroad program -- the roads draw dry");
	DVLE_s* hl = shaders_get(SHADER_HEADLIGHT);
	if (hl) {
		shaderProgramInit(&s_hlProg);
		shaderProgramSetVsh(&s_hlProg, hl);
		s_hMvp = shaderInstanceGetUniformLocation(s_hlProg.vertexShader, "mvp");
		s_hPosoff = shaderInstanceGetUniformLocation(s_hlProg.vertexShader, "posoff");
		s_hRows = shaderInstanceGetUniformLocation(s_hlProg.vertexShader, "hl");
		s_hFade = shaderInstanceGetUniformLocation(s_hlProg.vertexShader, "fade");
		s_hlReady = s_hMvp >= 0 && s_hRows >= 0 && s_hFade >= 0;
	}
	if (!s_hlReady)
		mlog("no headlight program -- no headlight on the world");
	s_clearQuad = (float*)linearAlloc(4 * NFSC_VERTEX);
	if (s_clearQuad) {
		static const float xy[4][2] = { { -1.0f, -1.0f }, { 1.0f, -1.0f }, { -1.0f, 1.0f }, { 1.0f, 1.0f } };
		memset(s_clearQuad, 0, 4 * NFSC_VERTEX);
		for (int k = 0; k < 4; k++) {
			s_clearQuad[k * 8 + 0] = xy[k][0];
			s_clearQuad[k * 8 + 1] = xy[k][1];
			s_clearQuad[k * 8 + 2] = -0.5f; // PICA clips z > 0 (clip space z is -w..0)
		}
		GSPGPU_FlushDataCache(s_clearQuad, 4 * NFSC_VERTEX);
	}
	static const ShaderId ids[LAYER_COUNT] = { SHADER_CARSH, SHADER_CARSPEC, SHADER_CARENV };
	static const char* const names[8] = { "mvp", "sh", "eye", "matD0", "matD1", "matS0", "matS1", "envm" };
	int* const locs[8] = { &s_cMvp, &s_cSh, &s_cEye, &s_cMatD0, &s_cMatD1, &s_cMatS0, &s_cMatS1, &s_cEnvm };
	int loaded = 0;
	for (int k = 0; k < 8; k++)
		*locs[k] = -1;
	for (int l = 0; l < LAYER_COUNT; l++) {
		DVLE_s* dvle = shaders_get(ids[l]);
		if (!dvle)
			break;
		shaderProgramInit(&s_carProg[l]);
		shaderProgramSetVsh(&s_carProg[l], dvle);
		// A program may leave out a uniform it does not read; one it has must sit where the
		// others have it, since the values are uploaded once for all three.
		bool same = true;
		for (int k = 0; k < 8; k++) {
			const int at = shaderInstanceGetUniformLocation(s_carProg[l].vertexShader, names[k]);
			if (at < 0)
				continue;
			if (*locs[k] < 0)
				*locs[k] = at;
			else if (*locs[k] != at)
				same = false;
		}
		if (!same) {
			mlog("car program %d: its uniforms sit elsewhere than carsh's -- not used", l);
			break;
		}
		loaded++;
	}
	s_carReady = loaded >= 1 && s_cMvp >= 0 && s_cSh >= 0 && s_cEye >= 0 && s_cMatD0 >= 0 && s_cMatD1 >= 0;
	s_shineReady = s_carReady && loaded == LAYER_COUNT && s_cMatS0 >= 0 && s_cMatS1 >= 0 && s_cEnvm >= 0;
	if (!s_carReady)
		mlog("carsh.v.pica failed to load -- lit models are not drawn");
	else if (!s_shineReady)
		mlog("carspec/carenv.v.pica failed to load -- the car is drawn without its shine");
	return true;
}

static u32 rd32(const u8* p) {
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24);
}
static u16 rd16(const u8* p) {
	return (u16)(p[0] | (p[1] << 8));
}

// Each texture that is an animation's frame (model3d_set_tex_anims): its animation, its frame
// number and the model's texture for each frame.
static void bindAnims(Model3D* m, const char* path) {
	if (!s_nanim || m->lit)
		return;
	for (int i = 0; i < m->numTex; i++) {
		for (int a = 0; a < s_nanim; a++)
			for (int k = 0; k < s_anim[a].n; k++) {
				if (s_anim[a].frame[k] != m->hash[i])
					continue;
				if (!m->animOf) {
					m->animOf = (u8*)calloc((size_t)m->numTex, 1);
					m->animPos = (u8*)calloc((size_t)m->numTex, 1);
					m->animTex = (s16*)malloc((size_t)m->numTex * TEXANIM_FRAMES * sizeof(s16));
					if (!m->animOf || !m->animPos || !m->animTex) {
						free(m->animOf);
						free(m->animPos);
						free(m->animTex);
						m->animOf = m->animPos = NULL;
						m->animTex = NULL;
						return;
					}
				}
				m->animOf[i] = (u8)(a + 1);
				m->animPos[i] = (u8)k;
				for (int j = 0; j < TEXANIM_FRAMES; j++) {
					s16 t = -1;
					for (int q = 0; j < s_anim[a].n && q < m->numTex; q++)
						if (m->hash[q] == s_anim[a].frame[j]) {
							t = (s16)q;
							break;
						}
					m->animTex[i * TEXANIM_FRAMES + j] = t;
				}
				goto next;
			}
	next:;
	}
	if (m->animOf) {
		int n = 0, frames = 0;
		for (int i = 0; i < m->numTex; i++)
			if (m->animOf[i]) {
				n++;
				for (int j = 0; j < s_anim[m->animOf[i] - 1].n; j++)
					frames += m->animTex[i * TEXANIM_FRAMES + j] >= 0;
			}
		mlog("%s: %d animated textures (%d frame slots found)", path, n, frames);
	}
}

void model3d_free(Model3D* m) {
	if (!m)
		return;
	if (m->tex) {
		for (int i = 0; i < m->numTex; i++)
			if (m->tex[i].data && (!m->own || m->own[i]))
				C3D_TexDelete(&m->tex[i]);
		free(m->tex);
	}
	free(m->own);
	free(m->mat);
	free(m->hash);
	free(m->animOf);
	free(m->animPos);
	free(m->animTex);
	free(m->batches);
	if (m->verts)
		linearFree(m->verts);
	if (m->indices)
		linearFree(m->indices);
	free(m);
}

Model3D* model3d_load(const char* path) {
	FILE* f = fopen(path, "rb");
	if (!f) {
		mlog("%s: not found", path);
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	u8* d = size > NFSC_HEADER ? (u8*)malloc((size_t)size) : NULL;
	const bool ok = d && fread(d, 1, (size_t)size, f) == (size_t)size;
	fclose(f);
	Model3D* m = ok ? model3d_load_mem(path, d, (size_t)size) : NULL;
	if (!ok)
		mlog("%s: not an .nfsc v%d", path, NFSC_VERSION);
	free(d);
	return m;
}

// NFSUG-3DS (#93 step B): the parse, over bytes the caller keeps -- carbuild.c builds the car's
// .nfsc in memory.
// NFSUG-3DS (PORT, performance): a lit model's opaque batches that share a texture, a light
// material and the reflection flag drawn as one range. Each layer draws every opaque batch
// before the next layer, depth tested, and the specular and reflection layers add with
// saturation, so the order inside a layer does not change the picture; one draw instead of
// several saves citro3d's per-draw cost (#61, about 15 us a draw on Azahar). The blended
// batches keep their drawing order, after the opaque ones; only neighbours in it join. Rewrites m->batches and the index data `src`
// into `dst` (numIndices long); returns the new batch count.
// NFSUG-3DS (PORT, performance; NFSU2-3DS model3d.c matAdds, with UG1's shaders): whether the
// specular / reflection layer of light material `index` can add anything. The specular adds
// 4 A0 CLR1 with CLR1.rgb = SH(R).rgb (SpecMin + SpecRange F) I (carspec.v.pica): 0 when SpecMin
// and SpecRange are 0. The reflection adds 4 A0 env lerp(K1, K0, CLR1.a): 0 when K0 = K1 = 0.
// Both are 0 when A0's CLR0.a = sat(MinA + RangeA d), d = N.V in [-1, 1], cannot leave 0.
static bool matAdds(u8 index, bool env) {
	const LightMat* L = lightmat_at(index);
	if (!L)
		return true;
	if (L->minA + fabsf(L->rangeA) <= 0.0f)
		return false;
	for (int c = 0; c < 3; c++) {
		if (env ? (L->k0[c] || L->k1[c]) : (L->specMin[c] != 0.0f || L->specRange[c] != 0.0f))
			return true;
	}
	return false;
}

static int mergeLitBatches(Model3D* m, const u16* src, u16* dst) {
	Batch* out = (Batch*)calloc((size_t)m->numBatches + 1, sizeof(Batch));
	bool* used = (bool*)calloc((size_t)m->numBatches + 1, sizeof(bool));
	if (!out || !used) {
		free(out);
		free(used);
		memcpy(dst, src, (size_t)m->numIndices * 2);
		return m->numBatches;
	}
	int n = 0;
	u32 at = 0;
	for (int i = 0; i < m->numBatches; i++) {
		const Batch* a = &m->batches[i];
		if (used[i] || !a->indexCount || MAT_BLEND(m->mat[a->tex]) != MAT_BLEND_OPAQUE)
			continue;
		Batch* o = &out[n++];
		*o = *a;
		o->firstIndex = at;
		o->indexCount = 0;
		for (int j = i; j < m->numBatches; j++) {
			const Batch* b = &m->batches[j];
			if (used[j] || !b->indexCount || b->tex != a->tex || b->mat != a->mat || b->env != a->env ||
			    b->tag != a->tag)
				continue;
			used[j] = true;
			memcpy(dst + at, src + b->firstIndex, (size_t)b->indexCount * 2);
			at += b->indexCount;
			o->indexCount += b->indexCount;
		}
	}
	// The blended ones in drawPass's order (rendering order, then file order); a batch that
	// follows one with the same texture, material and flag joins it, as one draw lays its
	// triangles down in the same order the two draws did.
	const int firstBlended = n;
	for (int order = 0; order < 8; order++) {
		for (int i = 0; i < m->numBatches; i++) {
			const Batch* a = &m->batches[i];
			if (!a->indexCount || MAT_BLEND(m->mat[a->tex]) == MAT_BLEND_OPAQUE || MAT_ORDER(m->mat[a->tex]) != order)
				continue;
			Batch* last = n > firstBlended ? &out[n - 1] : NULL;
			if (last && last->tex == a->tex && last->mat == a->mat && last->env == a->env && last->tag == a->tag) {
				memcpy(dst + at, src + a->firstIndex, (size_t)a->indexCount * 2);
				at += a->indexCount;
				last->indexCount += a->indexCount;
				continue;
			}
			Batch* o = &out[n++];
			*o = *a;
			o->firstIndex = at;
			memcpy(dst + at, src + a->firstIndex, (size_t)a->indexCount * 2);
			at += a->indexCount;
		}
	}
	free(used);
	free(m->batches);
	m->batches = out;
	return n;
}

void* model3d_pool(const Model3D* m, int* numVerts) {
	if (numVerts)
		*numVerts = m ? m->numVerts : 0;
	return m ? m->verts : NULL;
}

void model3d_use_pool(Model3D* m, void* pool) {
	if (m)
		m->drawVerts = pool;
}

Model3D* model3d_load_mem(const char* path, const u8* d, size_t size) {
	return model3d_load_mem_shared(path, d, size, NULL);
}

Model3D* model3d_load_mem_shared(const char* path, const u8* d, size_t size, const Model3D* texFrom) {
	return model3d_load_mem_tagged(path, d, size, texFrom, NULL, 0);
}

Model3D* model3d_load_mem_tagged(const char* path, const u8* d, size_t size, const Model3D* texFrom,
                                 const u8* tags, int ntags) {
	if (!d || size <= NFSC_HEADER || memcmp(d, "NFSC", 4) || rd32(d + 4) != NFSC_VERSION) {
		mlog("%s: not an .nfsc v%d", path, NFSC_VERSION);
		return NULL;
	}
	Model3D* m = (Model3D*)calloc(1, sizeof(Model3D));
	m->numTex = (int)rd32(d + 8);
	m->numBatches = (int)rd32(d + 12);
	m->numVerts = (int)rd32(d + 16);
	m->numIndices = (int)rd32(d + 20);
	const u32 blobOff = rd32(d + 0x30), blobSize = rd32(d + 0x34);
	m->lit = rd32(d + 0x38) == 0;
	const size_t texAt = NFSC_HEADER, batchAt = texAt + (size_t)m->numTex * NFSC_TEXENTRY;
	const size_t vertAt = batchAt + (size_t)m->numBatches * NFSC_BATCH;
	const size_t idxAt = vertAt + (size_t)m->numVerts * NFSC_VERTEX;
	if (idxAt + (size_t)m->numIndices * 2 > (size_t)size || (size_t)blobOff + blobSize > (size_t)size) {
		mlog("%s: truncated", path);
		model3d_free(m);
		return NULL;
	}
	m->tex = (C3D_Tex*)calloc((size_t)m->numTex + 1, sizeof(C3D_Tex));
	m->mat = (u16*)calloc((size_t)m->numTex + 1, sizeof(u16));
	m->hash = (u32*)calloc((size_t)m->numTex + 1, sizeof(u32));
	m->own = (u8*)calloc((size_t)m->numTex + 1, 1);
	u32 texBytes = 0;
	int borrowed = 0;
	for (int i = 0; i < m->numTex; i++) {
		const u8* e = d + texAt + (size_t)i * NFSC_TEXENTRY;
		const u16 w = rd16(e + 4), h = rd16(e + 6), fmtField = rd16(e + 8);
		const u32 off = rd32(e + 12);
		const int lvl = (fmtField >> 8) & 0xF;
		const int fmtCode = fmtField & 0xFF;
		const GPU_TEXCOLOR fmt = fmtCode == 0 ? GPU_RGB565 : fmtCode == 2 ? GPU_RGBA8 : GPU_RGBA4;
		m->mat[i] = rd16(e + 10);
		m->hash[i] = rd32(e);
		if (MAT_BLEND(m->mat[i]) != MAT_BLEND_OPAQUE)
			m->anyBlended = true;
		if (off == 0xFFFFFFFFu) {
			// NFSUG-3DS: the texture's pixels are texFrom's (its C3D_Tex, not a copy).
			const C3D_Tex* t = model3d_texture(texFrom, m->hash[i]);
			if (t) {
				m->tex[i] = *t;
				borrowed++;
			} else
				mlog("%s: texture %d (0x%08lx) is shared and its model lacks it", path, i, (unsigned long)m->hash[i]);
			continue;
		}
		m->own[i] = 1;
		C3D_TexInitParams p = { w, h, (u8)lvl, fmt, GPU_TEX_2D, false };
		if (!C3D_TexInitWithParams(&m->tex[i], NULL, p)) {
			mlog("%s: texture %d (%ux%u) -- no linear memory", path, i, w, h);
			continue;
		}
		const u32 total = C3D_TexCalcTotalSize(m->tex[i].size, lvl);
		if ((size_t)blobOff + off + total > (size_t)size) {
			C3D_TexDelete(&m->tex[i]);
			memset(&m->tex[i], 0, sizeof(C3D_Tex));
			continue;
		}
		memcpy(m->tex[i].data, d + blobOff + off, total);
		C3D_TexFlush(&m->tex[i]);
		C3D_TexSetFilter(&m->tex[i], GPU_LINEAR, GPU_LINEAR);
		C3D_TexSetFilterMipmap(&m->tex[i], GPU_LINEAR);
		C3D_TexSetWrap(&m->tex[i], GPU_REPEAT, GPU_REPEAT);
		texBytes += total;
	}
	m->batches = (Batch*)calloc((size_t)m->numBatches + 1, sizeof(Batch));
	for (int i = 0; i < m->numBatches; i++) {
		const u8* b = d + batchAt + (size_t)i * NFSC_BATCH;
		Batch* o = &m->batches[i];
		o->firstIndex = rd32(b);
		o->indexCount = rd32(b + 4);
		o->tag = tags && i < ntags ? tags[i] : 0;
		o->tex = (s32)rd32(b + 8);
		o->flags = rd32(b + 12);
		if (m->lit) {
			// The s16 index, and the strip flags above it (model3d.h).
			o->tex = (s16)(rd32(b + 8) & 0xFFFF);
			o->env = ((rd32(b + 8) >> 16) & 0x100) != 0;
		}
		if (o->firstIndex + o->indexCount > (u32)m->numIndices)
			o->indexCount = 0;
		if (m->lit) {
			// elGetLightMaterial (0x8016369c): the name's material, else DEFAULT.
			o->mat = lightmat_index(lightmat_get(o->flags));
			if (o->mat == 0xff && o->indexCount) {
				mlog("%s: no light materials (GLOBAL/LIGHTMATS.nfsl) -- batch %d not drawn", path, i);
				o->indexCount = 0;
			} else {
				o->specAdds = matAdds(o->mat, false);
				o->envAdds = o->env && matAdds(o->mat, true);
			}
		}
		if (o->tex < 0 || o->tex >= m->numTex || !m->tex[o->tex].data) {
			// A texture retail has and the pack does not (scene_pack.py lists them). PORT:
			// drawn as nothing rather than in a made-up colour.
			m->missing++;
			o->indexCount = 0;
		}
	}
	// A textures-only pack (FE_FLARES.NFSC) has no geometry.
	m->verts = m->numVerts ? linearAlloc((size_t)m->numVerts * NFSC_VERTEX) : NULL;
	m->indices = (u16*)linearAlloc((size_t)m->numIndices * 2 + 4);
	if ((m->numVerts && !m->verts) || !m->indices) {
		mlog("%s: no linear memory for %d vertices", path, m->numVerts);
		model3d_free(m);
		return NULL;
	}
	if (m->verts) {
		memcpy(m->verts, d + vertAt, (size_t)m->numVerts * NFSC_VERTEX);
		GSPGPU_FlushDataCache(m->verts, (u32)m->numVerts * NFSC_VERTEX);
	}
	bindAnims(m, path);
	const int fileBatches = m->numBatches;
	if (m->lit) {
		// The index data is u16-aligned in the file (model3d.h's layout).
		m->numBatches = mergeLitBatches(m, (const u16*)(const void*)(d + idxAt), m->indices);
	} else
		memcpy(m->indices, d + idxAt, (size_t)m->numIndices * 2);
	GSPGPU_FlushDataCache(m->indices, (u32)m->numIndices * 2);
	char layers[64] = "";
	if (m->lit) {
		int spec = 0, env = 0, blended = 0;
		for (int i = 0; i < m->numBatches; i++) {
			const Batch* b = &m->batches[i];
			spec += b->indexCount && b->specAdds;
			env += b->indexCount && b->envAdds;
			blended += b->indexCount && MAT_BLEND(m->mat[b->tex]) != MAT_BLEND_OPAQUE;
		}
		snprintf(layers, sizeof(layers), ", %d blended; specular on %d, reflection on %d", blended, spec, env);
	}
	char shared[32] = "";
	if (borrowed)
		snprintf(shared, sizeof(shared), ", %d shared", borrowed);
	mlog("%s: %d verts, %d tris, %d batches (%d drawn%s), %d textures (%lu KB%s)%s", path, m->numVerts,
		m->numIndices / 3, fileBatches, m->numBatches, layers, m->numTex, (unsigned long)(texBytes / 1024),
		shared, m->missing ? ", some batches lack their texture" : "");
	return m;
}

int model3d_set_tag_texture(Model3D* m, u8 tag, const C3D_Tex* t) {
	int n = 0;
	if (!m || !tag)
		return 0;
	for (int i = 0; i < m->numBatches; i++)
		if (m->batches[i].tag == tag) {
			m->batches[i].over = t;
			n++;
		}
	return n;
}

int model3d_missing_batches(const Model3D* m) {
	return m ? m->missing : 0;
}

void model3d_set_tex_anims(const u8* d, size_t size) {
	s_nanim = 0;
	memset(s_animCur, 0, sizeof s_animCur);
	if (!d || size < 0x10 || memcmp(d, "NFTA", 4) || rd32(d + 4) != 1)
		return;
	const u32 n = rd32(d + 8);
	for (u32 k = 0; k < n && s_nanim < TEXANIM_MAX && 0x10 + (k + 1) * 0x50 <= size; k++) {
		const u8* r = d + 0x10 + k * 0x50;
		TexAnim* a = &s_anim[s_nanim];
		const u32 frames = rd32(r);
		if (frames < 2 || frames > TEXANIM_FRAMES)
			continue;
		a->n = (u8)frames;
		a->fps = (u8)rd32(r + 4);
		a->timebase = (u8)rd32(r + 8);
		for (int j = 0; j < TEXANIM_FRAMES; j++)
			a->frame[j] = rd32(r + 16 + 4 * j);
		s_nanim++;
	}
}

int model3d_num_tex_anims(void) {
	return s_nanim;
}

// UpdateTextureAnimations 0x80164f50: f = (int)(fps x ticks x 1/60 (0x80281820)) % n, from
// RealTimeFrames (time base 0, r13-0x6888) or the other counter (1, r13-0x68ac). PORT: both
// from the 3DS clock in seconds.
// PORT (user, 2026-11-25): the clock stops while the race is paused (model3d_pause_anims), so
// the barriers' chevrons and the other animated textures hold under the pause menu.
static bool s_animPaused;
static u64 s_animLast, s_animMs;
void model3d_pause_anims(bool paused) {
	s_animPaused = paused;
}
static void tickAnims(void) {
	const u64 now = osGetTime();
	if (s_animLast && !s_animPaused)
		s_animMs += now - s_animLast;
	s_animLast = now;
	// ANIMATEDTEXTURE 0 (TASKS.md #100): Speed.exe 0x545ea0 keeps counting but swaps no texture, so
	// each animation holds the frame it shows.
	if (!s_nanim || !GFX(ANIMATEDTEXTURE))
		return;
	const u64 ms = s_animMs;
	for (int a = 0; a < s_nanim; a++)
		s_animCur[a] = (u8)((ms * s_anim[a].fps / 1000) % s_anim[a].n);
}

// The texture batch texture `i` draws with now: frame (pos + f) % n's.
static inline int animTexIdx(const Model3D* m, int i) {
	if (!m->animOf || !m->animOf[i])
		return i;
	const int a = m->animOf[i] - 1;
	const int t = m->animTex[i * TEXANIM_FRAMES + (m->animPos[i] + s_animCur[a]) % s_anim[a].n];
	return t >= 0 && m->tex[t].data ? t : i;
}

const C3D_Tex* model3d_texture(const Model3D* m, u32 hash) {
	if (!m)
		return NULL;
	for (int i = 0; i < m->numTex; i++)
		if (m->hash[i] == hash && m->tex[i].data)
			return &m->tex[i];
	return NULL;
}

static void bindScene(void) {
	if (s_bound == BOUND_SCENE)
		return;
	s_bound = BOUND_SCENE;
	C3D_BindProgram(&s_prog);
	// ambient 0, gain 1, 1/gamma 1, no vertex alpha (scene.v.pica): the colour as baked.
	C3D_FVUnifSet(GPU_VERTEX_SHADER, s_uShade, 0.0f, 1.0f, 1.0f, 0.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, s_uUvoff, 0.0f, 0.0f, 0.0f, 0.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, s_uPosoff, 0.0f, 0.0f, 0.0f, 0.0f);
}

static C3D_TexEnv* tevStage(int st) {
	C3D_TexEnv* e = C3D_GetTexEnv(st);
	C3D_TexEnvInit(e);
	return e;
}

// Texture x colour x 2 (the FE rooms' combiner); alpha texture x colour (the colour's is 1).
static void sceneTev(void) {
	C3D_TexEnv* env = tevStage(0);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
	C3D_TexEnvScale(env, C3D_RGB, GPU_TEVSCALE_2);
	for (int st = 1; st < 6; st++)
		tevStage(st);
}

void model3d_begin(void) {
	tickAnims();
	model3d_resume();
}

void model3d_resume(void) {
	sc_forget();
	s_bound = BOUND_NONE;
	bindScene();
	C3D_AttrInfo* ai = C3D_GetAttrInfo();
	AttrInfo_Init(ai);
	AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 3); // v0 position
	AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 3); // v1 baked colour
	AttrInfo_AddLoader(ai, 2, GPU_FLOAT, 2); // v2 uv (a lit model has its normal in v1)
	sceneTev();
	C3D_CullFace(GPU_CULL_NONE);
	sc_depth_test(true, GPU_GREATER, GPU_WRITE_ALL);
	sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	sc_alpha_test(false, GPU_ALWAYS, 0);
}

static void drawRange(const Model3D* m, int texIdx, const Batch* b) {
	if (m->lit && (int)b->mat != s_boundMat) {
		// UpdatePlatInfo's (DiffMin, MinA) and (DiffRange, RangeA), for carsh.v.pica.
		const LightMat* L = lightmat_at(b->mat);
		s_boundMat = b->mat;
		s_stats.mats++;
		C3D_FVUnifSet(GPU_VERTEX_SHADER, s_cMatD0, L->diffMin[0], L->diffMin[1], L->diffMin[2], L->minA);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, s_cMatD1, L->diffRange[0], L->diffRange[1], L->diffRange[2],
			L->rangeA);
		// (SpecMin, SpecPower) and (SpecRange, EnvPower), for carspec/carenv.v.pica.
		if (s_shineReady) {
			C3D_FVUnifSet(GPU_VERTEX_SHADER, s_cMatS0, L->specMin[0], L->specMin[1], L->specMin[2],
				L->specPower);
			C3D_FVUnifSet(GPU_VERTEX_SHADER, s_cMatS1, L->specRange[0], L->specRange[1], L->specRange[2],
				L->envPower);
		}
	}
	sc_tex0(b->over ? (C3D_Tex*)b->over : &m->tex[animTexIdx(m, texIdx)]);
	C3D_DrawElements(GPU_TRIANGLES, (int)b->indexCount, C3D_UNSIGNED_SHORT, m->indices + b->firstIndex);
	s_stats.draws++;
	s_stats.idx += b->indexCount;
}

// The batches a draw takes: [lo0, hi0) and [lo1, hi1) (NFSUG-3DS #67; model3d_draw takes all).
typedef struct {
	int lo0, hi0, lo1, hi1;
	const u16* list; // model3d_draw_list: the batches to draw instead of the runs
	int n;
} Runs;

static bool inRuns(const Runs* r, int i) {
	return (i >= r->lo0 && i < r->hi0) || (i >= r->lo1 && i < r->hi1);
}

// The k-th batch a pass looks at, or -1 to pass over it.
static inline int runBatch(const Runs* r, int k) {
	if (r->list)
		return r->list[k];
	return inRuns(r, k) ? k : -1;
}

static void drawPass(const Model3D* m, Model3DPass pass, const Runs* r);

// NFSUG-3DS (#56): ps_Model 2 (docs/retail_wet_road.md) for the wet batches of the runs `r`:
//   stage 0: colour road x baked (to the combiner buffer), alpha road.a x 0.5 (the constant's)
//   stage 1: colour lerp(reflection, road x baked, a) = reflection x a + road x (1 - a)
//   stage 2: colour + the buffer's road x baked: road x (2 - a) + reflection x a
// Unit 0 holds the reflection picture (projection mode, wetroad.v.pica's s/q, t/q), unit 1 the
// road. The caller's mvp is s_wetMvp (model3d_draw_list / _runs keep it).
static void drawWet(const Model3D* m, const Runs* r) {
	C3D_BindProgram(&s_wetProg);
	s_bound = BOUND_WET;
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_wMvp, &s_wetMvp);
	if (s_wPosoff >= 0)
		C3D_FVUnifSet(GPU_VERTEX_SHADER, s_wPosoff, 0.0f, 0.0f, 0.0f, 0.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, s_wWet, s_wetST[0], s_wetST[1], s_wetST[2], s_wetST[3]);
	C3D_TexEnv* e0 = tevStage(0);
	C3D_TexEnvSrc(e0, C3D_RGB, GPU_TEXTURE1, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(e0, C3D_RGB, GPU_MODULATE);
	C3D_TexEnvSrc(e0, C3D_Alpha, GPU_TEXTURE1, GPU_CONSTANT, GPU_CONSTANT);
	C3D_TexEnvFunc(e0, C3D_Alpha, GPU_MODULATE);
	C3D_TexEnvColor(e0, 0x80000000u);
	C3D_TexEnv* e1 = tevStage(1);
	C3D_TexEnvSrc(e1, C3D_RGB, GPU_TEXTURE0, GPU_PREVIOUS, GPU_PREVIOUS);
	C3D_TexEnvOpRgb(e1, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA);
	C3D_TexEnvFunc(e1, C3D_RGB, GPU_INTERPOLATE);
	C3D_TexEnvSrc(e1, C3D_Alpha, GPU_PREVIOUS, GPU_PREVIOUS, GPU_PREVIOUS);
	C3D_TexEnvFunc(e1, C3D_Alpha, GPU_REPLACE);
	C3D_TexEnv* e2 = tevStage(2);
	C3D_TexEnvSrc(e2, C3D_RGB, GPU_PREVIOUS, GPU_PREVIOUS_BUFFER, GPU_PREVIOUS);
	C3D_TexEnvFunc(e2, C3D_RGB, GPU_ADD);
	C3D_TexEnvSrc(e2, C3D_Alpha, GPU_PREVIOUS, GPU_PREVIOUS, GPU_PREVIOUS);
	C3D_TexEnvFunc(e2, C3D_Alpha, GPU_REPLACE);
	C3D_TexEnvBufUpdate(C3D_RGB, 1); // stage 0's colour into the buffer stages 1 and 2 read
	sc_tex0(s_wetTex);
	const int nk = r->list ? r->n : m->numBatches;
	const C3D_Tex* road = NULL;  // what unit 1 holds now
	for (int k = 0; k < nk; k++) {
		const int i = runBatch(r, k);
		if (i < 0 || i >= m->numBatches)
			continue;
		const Batch* b = &m->batches[i];
		if (!b->indexCount || !(b->flags & BATCH_WET_ROAD) || MAT_BLEND(m->mat[b->tex]) != MAT_BLEND_OPAQUE)
			continue;
		road = &m->tex[animTexIdx(m, b->tex)];
		C3D_TexBind(1, (C3D_Tex*)road);
		C3D_DrawElements(GPU_TRIANGLES, (int)b->indexCount, C3D_UNSIGNED_SHORT, m->indices + b->firstIndex);
		s_stats.draws++;
		s_stats.idx += b->indexCount;
		s_wetDrawn++;
	}
	// Not C3D_TexBind(1, NULL): citro3d 1.7.1 reads the texture there first, a NULL faults on
	// hardware (Luma data abort, far 0xc; Azahar lets it read).
	if (road)
		model3d_tex_unit_off(1, road);
	C3D_TexEnvBufUpdate(C3D_Both, 0);
	sceneTev();
	bindScene();
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_uMvp, &s_wetMvp);
}

void model3d_set_wet(C3D_Tex* refl, const float st[4]) {
	s_wetTex = refl;
	if (st)
		memcpy(s_wetST, st, sizeof(s_wetST));
}

u32 model3d_wet_take(void) {
	const u32 n = s_wetDrawn;
	s_wetDrawn = 0;
	return n;
}

// NFSUG-3DS (#56): fills the bound target with `rgba` and its depth with the far end (the world's
// GPU_GREATER), drawn as envmap.c's envClear (a quad, not a GX fill). Between model3d_begin/_end.
void model3d_clear(u32 rgba) {
	if (!s_ready || !s_clearQuad)
		return;
	sc_forget();
	bindScene();
	C3D_Mtx id;
	Mtx_Identity(&id);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_uMvp, &id);
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, s_clearQuad, NFSC_VERTEX, 3, 0x210);
	C3D_TexEnv* env = tevStage(0);
	C3D_TexEnvSrc(env, C3D_Both, GPU_CONSTANT, GPU_CONSTANT, GPU_CONSTANT);
	C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
	C3D_TexEnvColor(env, rgba);
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	C3D_DepthTest(true, GPU_ALWAYS, GPU_WRITE_ALL);
	C3D_DepthMap(true, 0.0f, 0.0f);
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
	C3D_DepthMap(true, -1.0f, 0.0f);
	sc_forget();
	sceneTev();
	sc_depth_test(true, GPU_GREATER, GPU_WRITE_ALL);
	sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	sc_alpha_test(false, GPU_ALWAYS, 0);
}

void model3d_draw(const Model3D* m, const C3D_Mtx* mvp, Model3DPass pass) {
	sc_forget();
	if (!m || !s_ready || m->lit)
		return;
	if (pass == MODEL3D_BLENDED && !m->anyBlended)
		return;
	bindScene();
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_uMvp, mvp);
	const Runs all = { 0, m->numBatches, 0, 0 };
	drawPass(m, pass, &all);
}

// NFSUG-3DS (#67): a track section's runs (tools/track_pack.py lays its batches out as always,
// forward-race and reverse-race runs; trackworld.c picks two).
void model3d_draw_runs(const Model3D* m, const C3D_Mtx* mvp, Model3DPass pass, int lo0, int hi0,
	int lo1, int hi1) {
	sc_forget();
	if (!m || !s_ready || m->lit)
		return;
	if (pass == MODEL3D_BLENDED && !m->anyBlended)
		return;
	bindScene();
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_uMvp, mvp);
	s_wetMvp = *mvp;
	const Runs r = { lo0, hi0, lo1, hi1, NULL, 0 };
	drawPass(m, pass, &r);
}

void model3d_draw_list(const Model3D* m, const C3D_Mtx* mvp, Model3DPass pass, const u16* list, int n) {
	sc_forget();
	if (!m || !s_ready || m->lit || !list || n <= 0)
		return;
	if (pass == MODEL3D_BLENDED && !m->anyBlended)
		return;
	bindScene();
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_uMvp, mvp);
	s_wetMvp = *mvp;
	const Runs r = { 0, 0, 0, 0, list, n };
	drawPass(m, pass, &r);
}

// NFSUG-3DS (#100, HEADLIGHTS): the beam and where it falls; NULL turns it off.
void model3d_set_headlight(const C3D_Tex* beam, const float rows[3][4], const float fade[3], u32 rgb) {
	s_hlOn = beam && s_hlReady;
	if (!s_hlOn)
		return;
	s_hlTex = *beam;
	s_hlTex.param = (s_hlTex.param & ~GPU_TEXTURE_MODE(7)) | GPU_TEXTURE_MODE(GPU_TEX_PROJECTION);
	C3D_TexSetWrap(&s_hlTex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
	memcpy(s_hlRows, rows, sizeof(s_hlRows));
	memcpy(s_hlFade, fade, sizeof(s_hlFade));
	s_hlColor = rgb;
}

u32 model3d_headlight_take(void) {
	const u32 n = s_hlDrawn;
	s_hlDrawn = 0;
	return n;
}

// ps_Model 0x10 / 0xf's headlight term (eDataRender::Render 0x8025d738 for +0x14 & 0x200):
// stage 0 beam x headlight_rgb, stage 1 then (in the TEV, stage 1 of the GC's three) added to the
// baked colour and times the texture x 2. Drawn here as its own pass over the opaque batches,
// added ONE / ONE where the world's depth is: texture x beam x rgb x 2 x the fade.
//   stage 0: unit 0 (the beam, projective) x the constant (rgb); alpha unit 1's (the cut-out)
//   stage 1: x unit 1 (the batch's texture), x 2
//   stage 2: x the vertex colour (headlight.v.pica's fade)
void model3d_draw_headlight_list(const Model3D* m, const C3D_Mtx* mvp, const u16* list, int n) {
	sc_forget();
	if (!s_hlOn || !m || !s_ready || m->lit || !list || n <= 0)
		return;
	C3D_BindProgram(&s_hlProg);
	s_bound = BOUND_HEADLIGHT;
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_hMvp, mvp);
	if (s_hPosoff >= 0)
		C3D_FVUnifSet(GPU_VERTEX_SHADER, s_hPosoff, 0.0f, 0.0f, 0.0f, 0.0f);
	for (int k = 0; k < 3; k++)
		C3D_FVUnifSet(GPU_VERTEX_SHADER, s_hRows + k, s_hlRows[k][0], s_hlRows[k][1], s_hlRows[k][2],
			s_hlRows[k][3]);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, s_hFade, s_hlFade[0], s_hlFade[1], s_hlFade[2], 0.0f);
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, m->drawVerts ? m->drawVerts : m->verts, NFSC_VERTEX, 3, 0x210);
	C3D_TexEnv* e0 = tevStage(0);
	C3D_TexEnvSrc(e0, C3D_RGB, GPU_TEXTURE0, GPU_CONSTANT, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(e0, C3D_RGB, GPU_MODULATE);
	C3D_TexEnvSrc(e0, C3D_Alpha, GPU_TEXTURE1, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(e0, C3D_Alpha, GPU_REPLACE);
	C3D_TexEnvColor(e0, s_hlColor | 0xFF000000u);
	C3D_TexEnv* e1 = tevStage(1);
	C3D_TexEnvSrc(e1, C3D_RGB, GPU_PREVIOUS, GPU_TEXTURE1, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(e1, C3D_RGB, GPU_MODULATE);
	C3D_TexEnvScale(e1, C3D_RGB, GPU_TEVSCALE_2);
	C3D_TexEnvSrc(e1, C3D_Alpha, GPU_PREVIOUS, GPU_PREVIOUS, GPU_PREVIOUS);
	C3D_TexEnvFunc(e1, C3D_Alpha, GPU_REPLACE);
	C3D_TexEnv* e2 = tevStage(2);
	C3D_TexEnvSrc(e2, C3D_RGB, GPU_PREVIOUS, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(e2, C3D_RGB, GPU_MODULATE);
	C3D_TexEnvSrc(e2, C3D_Alpha, GPU_PREVIOUS, GPU_PREVIOUS, GPU_PREVIOUS);
	C3D_TexEnvFunc(e2, C3D_Alpha, GPU_REPLACE);
	sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ONE, GPU_ZERO, GPU_ONE);
	sc_depth_test(true, GPU_GEQUAL, GPU_WRITE_COLOR);
	sc_tex0(&s_hlTex);
	const C3D_Tex* last = NULL; // what unit 1 holds now
	int cut = -1;
	for (int k = 0; k < n; k++) {
		const int i = list[k];
		if (i < 0 || i >= m->numBatches)
			continue;
		const Batch* b = &m->batches[i];
		if (!b->indexCount || MAT_BLEND(m->mat[b->tex]) != MAT_BLEND_OPAQUE)
			continue;
		const int want = MAT_USAGE(m->mat[b->tex]) == MAT_USAGE_PUNCHTHROUGH;
		if (want != cut) {
			sc_alpha_test(want != 0, GPU_GREATER, want ? 0x40 : 0);
			cut = want;
		}
		const C3D_Tex* t = b->over ? b->over : &m->tex[animTexIdx(m, b->tex)];
		if (t != last) {
			C3D_TexBind(1, (C3D_Tex*)t);
			last = t;
		}
		C3D_DrawElements(GPU_TRIANGLES, (int)b->indexCount, C3D_UNSIGNED_SHORT, m->indices + b->firstIndex);
		s_stats.draws++;
		s_stats.idx += b->indexCount;
		s_hlDrawn++;
	}
	// As drawWet: never C3D_TexBind(1, NULL).
	if (last)
		model3d_tex_unit_off(1, last);
	sc_alpha_test(false, GPU_ALWAYS, 0);
	sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	sc_depth_test(true, GPU_GREATER, GPU_WRITE_ALL);
	sc_forget();
	sceneTev();
	bindScene();
}

int model3d_num_batches(const Model3D* m) {
	return m ? m->numBatches : 0;
}

// PORT: the neon grid's strips (CarRenderInfo::Render 0x80173c80, exAddColour of one colour per
// layer) as a TEV constant in place of the baked colour.
void model3d_draw_tinted(const Model3D* m, const C3D_Mtx* mvp, Model3DPass pass, u32 rgba) {
	sc_forget();
	if (!m || !s_ready || m->lit)
		return;
	if (pass == MODEL3D_BLENDED && !m->anyBlended)
		return;
	bindScene();
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_uMvp, mvp);
	C3D_TexEnv* env = tevStage(0);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_CONSTANT, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
	C3D_TexEnvColor(env, rgba);
	const Runs all = { 0, m->numBatches, 0, 0 };
	drawPass(m, pass, &all);
	sceneTev();
}

static void drawPass(const Model3D* m, Model3DPass pass, const Runs* r) {
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, m->drawVerts ? m->drawVerts : m->verts, NFSC_VERTEX, 3, 0x210);

	if (pass == MODEL3D_OPAQUE) {
		sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
		sc_depth_test(true, GPU_GREATER, GPU_WRITE_ALL);
		int cut = -1;
		const bool wet = s_wetTex && s_wetReady && !m->lit;
		bool anyWet = false;
		const int nk = r->list ? r->n : m->numBatches;
		for (int k = 0; k < nk; k++) {
			const int i = runBatch(r, k);
			if (i < 0 || i >= m->numBatches)
				continue;
			const Batch* b = &m->batches[i];
			if (!b->indexCount || MAT_BLEND(m->mat[b->tex]) != MAT_BLEND_OPAQUE)
				continue;
			if (wet && (b->flags & BATCH_WET_ROAD)) {
				anyWet = true;
				continue;
			}
			const int want = MAT_USAGE(m->mat[b->tex]) == MAT_USAGE_PUNCHTHROUGH;
			if (want != cut) {
				sc_alpha_test(want != 0, GPU_GREATER, want ? 0x40 : 0);
				cut = want;
			}
			drawRange(m, b->tex, b);
		}
		sc_alpha_test(false, GPU_ALWAYS, 0);
		if (anyWet)
			drawWet(m, r);
		return;
	}
	// Blended: in the textures' rendering order, then file order, as the TPK records ask.
	const int nk = r->list ? r->n : m->numBatches;
	for (int order = 0; order < 8; order++) {
		for (int k = 0; k < nk; k++) {
			const int i = runBatch(r, k);
			if (i < 0 || i >= m->numBatches)
				continue;
			const Batch* b = &m->batches[i];
			if (!b->indexCount)
				continue;
			const u16 mat = m->mat[b->tex];
			if (MAT_BLEND(mat) == MAT_BLEND_OPAQUE || MAT_ORDER(mat) != order)
				continue;
			if (MAT_BLEND(mat) == MAT_BLEND_ADDITIVE)
				sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_ZERO, GPU_ONE);
			else
				sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
					GPU_ZERO, GPU_ONE);
			const bool z = MAT_DEPTH(mat);
			sc_depth_test(true, GPU_GREATER, z ? GPU_WRITE_ALL : GPU_WRITE_COLOR);
			if (MAT_USAGE(mat) == MAT_USAGE_PUNCHTHROUGH)
				sc_alpha_test(true, GPU_GREATER, 0x40);
			else
				sc_alpha_test(!z, GPU_GREATER, 0);
			drawRange(m, b->tex, b);
		}
	}
	sc_alpha_test(false, GPU_ALWAYS, 0);
	sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	sc_depth_test(true, GPU_GREATER, GPU_WRITE_ALL);
}

void model3d_end(void) {
	sc_forget();
	// citro3d's C3D_Init defaults.
	sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA,
		GPU_ONE_MINUS_SRC_ALPHA);
	sc_alpha_test(false, GPU_ALWAYS, 0);
	C3D_TexEnvScale(C3D_GetTexEnv(0), C3D_RGB, GPU_TEVSCALE_1);
}

// ---- the front end's flare quads (flares.c) --------------------------------------------------
// Render(ePoly) 0x80006770 for a flare: GX_QUADS in the world, psModulate (TEV stage 0 2 x vertex
// colour, stage 1 times the texture), lighting off, and eSetBlendMode for the flare textures'
// AlphaBlendType 2: SRCALPHA, ONE with the Z test on and no Z write, no alpha test. A flare's four
// vertices share one colour, so the TEV takes it as a constant: flares.c hands in
// min(2 x vertex colour, 1) already.

void model3d_flares_begin(const C3D_Mtx* vp) {
	sc_forget();
	if (!s_ready)
		return;
	bindScene();
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_uMvp, vp);
	C3D_TexEnv* env = tevStage(0);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_CONSTANT, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
	for (int st = 1; st < 6; st++)
		tevStage(st);
	C3D_CullFace(GPU_CULL_NONE);
	sc_alpha_test(false, GPU_ALWAYS, 0);
	sc_depth_test(true, GPU_GREATER, GPU_WRITE_COLOR);
	sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
}

void model3d_flare_quad(const C3D_Tex* tex, const float v[4][3], u32 rgba) {
	sc_forget();
	if (!s_ready || !tex)
		return;
	C3D_TexEnvColor(C3D_GetTexEnv(0), rgba);
	sc_tex0((C3D_Tex*)tex);
	// uv (0,0) (1,0) (1,1) (0,1), V negated as the packs store it (scene_pack.py).
	static const float kUv[4][2] = { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, -1.0f }, { 0.0f, -1.0f } };
	C3D_ImmDrawBegin(GPU_TRIANGLE_FAN);
	for (int k = 0; k < 4; k++) {
		C3D_ImmSendAttrib(v[k][0], v[k][1], v[k][2], 1.0f);
		C3D_ImmSendAttrib(1.0f, 1.0f, 1.0f, 1.0f);
		C3D_ImmSendAttrib(kUv[k][0], kUv[k][1], 0.0f, 0.0f);
	}
	C3D_ImmDrawEnd();
	s_stats.draws++;
	s_stats.idx += (u32)(4 - 2) * 3;
}

void model3d_flares_end(void) {
	sc_forget();
	if (!s_ready)
		return;
	sceneTev();
	sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	sc_depth_test(true, GPU_GREATER, GPU_WRITE_ALL);
}

// ---- ground decals: the car shadow (carshadow.c) and skids (skids.c) ----------------------------
// CarRenderInfo::Render 0x80171cdc's fancy shadow (eBeginStrip / exBeginStrip strips of
// SHADOWRAMP) and SkidSet::Render 0x8019773c (an ePoly per skid segment): textures that blend
// SRCALPHA / INVSRCALPHA, Z tested without a write, under psModulate (texture x 2 x colour; the
// caller passes that colour already doubled and clamped). PORT: the vertices go to the PICA
// relative to a whole-metre point at the camera, with that translation folded into the matrix
// on the CPU -- scene.v.pica's floats have a 16-bit mantissa, and a decal a few centimetres over
// a road a kilometre out flickers through it on the 3DS otherwise (see scene.v.pica's posoff).

static float s_decalAt[3];
static bool s_decalVAlpha;

void model3d_decal_begin(const C3D_Mtx* vp, const float eye[3]) {
	for (int k = 0; k < 3; k++)
		s_decalAt[k] = floorf(eye[k]);
	C3D_Mtx t, m;
	Mtx_Identity(&t);
	Mtx_Translate(&t, s_decalAt[0], s_decalAt[1], s_decalAt[2], true);
	Mtx_Multiply(&m, vp, &t);
	model3d_flares_begin(&m);
	if (!s_ready)
		return;
	sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA,
		GPU_ONE_MINUS_SRC_ALPHA);
	s_decalVAlpha = false;
}

void model3d_decal_strip(const C3D_Tex* tex, const float (*v)[3], const float (*uv)[2], const float* alpha,
	int n, u32 rgba, bool fan) {
	sc_forget();
	if (!s_ready || !tex || n < 3)
		return;
	// Per-vertex alpha: scene.v.pica gives alpha = 1 + shade.w (colour.x - 1), so shade.w 1 and the
	// alpha in colour.x; the TEV takes RGB from the constant, alpha from the vertex.
	const bool va = alpha != NULL;
	if (va != s_decalVAlpha) {
		s_decalVAlpha = va;
		C3D_FVUnifSet(GPU_VERTEX_SHADER, s_uShade, 0.0f, 1.0f, 1.0f, va ? 1.0f : 0.0f);
		C3D_TexEnv* env = C3D_GetTexEnv(0);
		C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_CONSTANT, GPU_PRIMARY_COLOR);
		C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, va ? GPU_PRIMARY_COLOR : GPU_CONSTANT, GPU_PRIMARY_COLOR);
		C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
	}
	C3D_TexEnvColor(C3D_GetTexEnv(0), rgba);
	sc_tex0((C3D_Tex*)tex);
	C3D_ImmDrawBegin(fan ? GPU_TRIANGLE_FAN : GPU_TRIANGLE_STRIP);
	for (int k = 0; k < n; k++) {
		C3D_ImmSendAttrib(v[k][0] - s_decalAt[0], v[k][1] - s_decalAt[1], v[k][2] - s_decalAt[2], 1.0f);
		const float a = va ? alpha[k] : 1.0f;
		C3D_ImmSendAttrib(a, a, a, 1.0f);
		C3D_ImmSendAttrib(uv[k][0], -uv[k][1], 0.0f, 0.0f);  // V negated, as the packs store it
	}
	C3D_ImmDrawEnd();
	s_stats.draws++;
	s_stats.idx += (u32)(n - 2) * 3;
}

void model3d_decal_end(void) {
	if (s_ready && s_decalVAlpha)
		C3D_FVUnifSet(GPU_VERTEX_SHADER, s_uShade, 0.0f, 1.0f, 1.0f, 0.0f);
	s_decalVAlpha = false;
	model3d_flares_end();
}

// ---- particles (particles.c, #100) -------------------------------------------------------------
// AcidEffectSystem::RenderEffects 0x80015fb4: per group eSetTexture + eSetBlendMode(tex, 0) (the
// texture's AlphaBlendType: 0 opaque -- with the alpha test when its AlphaUsageType is 1 -- 2
// SRCALPHA / ONE, else SRCALPHA / INVSRCALPHA), then one camera-facing quad per particle with one
// vertex colour. PORT: 2 x texture x colour (psModulate's, as flares.c finds it; a guess, but
// RenderEffects halves the alpha, which gives full alpha only at 2 x), Z tested
// without a write for every blend; the vertices anchored at the camera as the decals are.

const C3D_Tex* model3d_texture_mat(const Model3D* m, u32 hash, int* mat) {
	if (!m)
		return NULL;
	for (int i = 0; i < m->numTex; i++)
		if (m->hash[i] == hash && m->tex[i].data) {
			if (mat)
				*mat = m->mat[i];
			return &m->tex[i];
		}
	return NULL;
}

void model3d_particles_begin(const C3D_Mtx* vp, const float eye[3]) {
	model3d_decal_begin(vp, eye);
	if (!s_ready)
		return;
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_CONSTANT, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
	C3D_TexEnvScale(env, C3D_Both, GPU_TEVSCALE_2);
}

void model3d_particles_texture(const C3D_Tex* tex, int mat) {
	sc_forget();
	if (!s_ready || !tex)
		return;
	sc_tex0((C3D_Tex*)tex);
	const int blend = MAT_BLEND(mat);
	if (blend == MAT_BLEND_OPAQUE)
		sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	else if (blend == MAT_BLEND_ADDITIVE)
		sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
	else
		sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA,
			GPU_ONE_MINUS_SRC_ALPHA);
	// eSetBlendMode's alpha test (GX_GREATER 40) for a punch-through texture.
	if (blend == MAT_BLEND_OPAQUE && MAT_USAGE(mat) == MAT_USAGE_PUNCHTHROUGH)
		sc_alpha_test(true, GPU_GREATER, 40);
	else
		sc_alpha_test(false, GPU_ALWAYS, 0);
}

void model3d_particle_quad(const float v[4][3], const float uv[4][2], u32 rgba) {
	sc_forget();
	if (!s_ready)
		return;
	C3D_TexEnvColor(C3D_GetTexEnv(0), rgba);
	C3D_ImmDrawBegin(GPU_TRIANGLE_FAN);
	for (int k = 0; k < 4; k++) {
		C3D_ImmSendAttrib(v[k][0] - s_decalAt[0], v[k][1] - s_decalAt[1], v[k][2] - s_decalAt[2], 1.0f);
		C3D_ImmSendAttrib(1.0f, 1.0f, 1.0f, 1.0f);
		C3D_ImmSendAttrib(uv[k][0], -uv[k][1], 0.0f, 0.0f);  // V negated, as the packs store it
	}
	C3D_ImmDrawEnd();
	s_stats.draws++;
	s_stats.idx += (u32)(4 - 2) * 3;
}

void model3d_particles_end(void) {
	sc_forget();
	if (s_ready) {
		sc_alpha_test(false, GPU_ALWAYS, 0);
		C3D_TexEnvScale(C3D_GetTexEnv(0), C3D_Both, GPU_TEVSCALE_1);
	}
	model3d_decal_end();
}

// ---- the HUD track map's polygons (trackmap.c) -------------------------------------------------
// eViewPlatInterface::Render(ePoly, TextureInfo, mode) 0x80006770: eSetTexture, eSetBlendMode
// 0x80009df8 from the texture (AlphaUsageType 1: the alpha test, GX_GREATER the reference
// r13-0x7dfa = 40 (_alphaTestFunc 0x80009d5c); AlphaBlendType 0 opaque, 2 SRCALPHA / ONE, 1 and
// 3..8 SRCALPHA / INVSRCALPHA, others opaque), vsScreen, then psModulate (mode 0) or
// psModulateNormalAsSTQ (mode 0x61, the map's projective texcoords): 2 x vertex colour times the
// texture, as flares.c finds psModulate. PORT: retail's blended textures test Z without writing
// it; the HUD's polygons draw over the finished race, so the test is left off (their own z, the
// draw order TrackMap gives them, is the painter's order they are drawn in). The colour
// interpolates perspective-correctly here, affinely on the GameCube (a fade across the tilted map
// only).

static shaderProgram_s s_hudProg;
static int s_hudProj = -1;
static bool s_hudTried, s_hudReady;

bool model3d_hud_begin(float screenW) {
	sc_forget();
	if (!s_hudTried) {
		s_hudTried = true;
		DVLE_s* d = shaders_get(SHADER_HUDMAP);
		if (d) {
			shaderProgramInit(&s_hudProg);
			shaderProgramSetVsh(&s_hudProg, d);
			s_hudProj = shaderInstanceGetUniformLocation(s_hudProg.vertexShader, "proj");
			s_hudReady = s_hudProj >= 0;
		}
		if (!s_hudReady)
			mlog("hudmap.v.pica failed to load -- the track map is not drawn");
	}
	if (!s_hudReady)
		return false;
	s_bound = BOUND_NONE;
	C3D_BindProgram(&s_hudProg);
	// The screen as C2D projects it (citro2d's C2D_SceneTarget: Mtx_OrthoTilt 0..width, 240..0;
	// 400 the top screen, 320 the bottom).
	C3D_Mtx proj;
	Mtx_OrthoTilt(&proj, 0.0f, screenW, 240.0f, 0.0f, 1.0f, -1.0f, true);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_hudProj, &proj);
	C3D_AttrInfo* ai = C3D_GetAttrInfo();
	AttrInfo_Init(ai);
	AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 4); // v0 position x w
	AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 4); // v1 colour
	AttrInfo_AddLoader(ai, 2, GPU_FLOAT, 2); // v2 texcoord
	// Stage 0: the vertex colour doubled (psModulate; the PICA clamps at 1); stage 1: times the
	// texture.
	C3D_TexEnv* env = tevStage(0);
	C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
	C3D_TexEnvScale(env, C3D_Both, GPU_TEVSCALE_2);
	env = tevStage(1);
	C3D_TexEnvSrc(env, C3D_Both, GPU_PREVIOUS, GPU_TEXTURE0, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
	for (int st = 2; st < 6; st++)
		tevStage(st);
	C3D_CullFace(GPU_CULL_NONE);
	sc_depth_test(false, GPU_ALWAYS, GPU_WRITE_COLOR);
	return true;
}

void model3d_hud_poly(const C3D_Tex* tex, const Model3DHudVert* v, int n, int alphaBlend, bool alphaTest) {
	if (!s_hudReady || !tex || n < 3)
		return;
	sc_tex0((C3D_Tex*)tex);
	sc_alpha_test(alphaTest, GPU_GREATER, 40);
	if (alphaBlend == 2)
		sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
	else if (alphaBlend == 1 || (alphaBlend >= 3 && alphaBlend <= 8))
		sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA,
			GPU_ONE_MINUS_SRC_ALPHA);
	else
		sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	C3D_ImmDrawBegin(GPU_TRIANGLE_FAN);
	for (int k = 0; k < n; k++) {
		const float w = v[k].q > 1e-6f ? 1.0f / v[k].q : 1e6f;
		C3D_ImmSendAttrib(v[k].x * w, v[k].y * w, 0.0f, w);
		C3D_ImmSendAttrib(v[k].rgba[0] / 255.0f, v[k].rgba[1] / 255.0f, v[k].rgba[2] / 255.0f, v[k].rgba[3] / 255.0f);
		C3D_ImmSendAttrib(v[k].s * w, v[k].t * w, 0.0f, 0.0f);
	}
	C3D_ImmDrawEnd();
	s_stats.draws++;
	s_stats.idx += (u32)(n - 2) * 3;
}

void model3d_hud_end(void) {
	sc_forget();
	s_bound = BOUND_NONE;
	if (!s_hudReady)
		return;
	C3D_TexEnvScale(C3D_GetTexEnv(0), C3D_Both, GPU_TEVSCALE_1);
	sc_alpha_test(false, GPU_ALWAYS, 0);
	sc_forget();
}

// ------------------------------------------------------------------ the lit path

// Irradiance::UpdateCoeffs (0x8015fe34): one light of colour `col` * s from unit direction d into
// the ten quadratic coefficients, each RGBA. The yz term takes c1 where the others take 2 c1.
static void shUpdate(float c[10][4], const float d[3], const float col[4], float s) {
	const float c1 = 0.429043f, c2 = 0.511664f, c3 = 0.743125f, c4 = 0.886227f, c5 = 0.247708f;
	const float x = d[0], y = d[1], z = d[2];
	for (int ch = 0; ch < 4; ch++) {
		const float f = col[ch] * s;
		const float l00 = 0.282095f * f;
		const float l2m2 = 1.092548f * f * x * y;
		const float l2m1 = 1.092548f * f * y * z;
		const float l21 = 1.092548f * f * x * z;
		const float l20 = 0.315392f * f * (3.0f * z * z - 1.0f);
		const float l22 = 0.546274f * f * (x * x - y * y);
		c[0][ch] += c4 * l00 - c5 * l20;
		c[1][ch] += c1 * l22;
		c[2][ch] -= c1 * l22;
		c[3][ch] += c3 * l20;
		c[4][ch] += 2.0f * c1 * l2m2;
		c[5][ch] += 2.0f * c1 * l21;
		c[6][ch] += c1 * l2m1;
		c[7][ch] += 2.0f * c2 * 0.488603f * f * x;
		c[8][ch] += 2.0f * c2 * 0.488603f * f * y;
		c[9][ch] += 2.0f * c2 * 0.488603f * f * z;
	}
}

// UpdateByDirectionalLight (0x80160094): the light from unit direction `d`, and a twentieth of it
// (0x80281598) negated from the far side.
static void shLight(float c[10][4], const float d[3], const float col[4]) {
	const float nd[3] = { -d[0], -d[1], -d[2] };
	shUpdate(c, d, col, 1.0f);
	shUpdate(c, nd, col, -1.0f / 20.0f);
}

// ShaperLightsFE (0x802c2bc4): eight records of { azimuth, elevation, intensity }; elSetupLights
// skips record 0 and takes the next seven (the last four are zero). TheGameFlowManager's state 3
// (the front end) picks it over ShaperLightsIG (0x802c2c24).
static const float k_shaperFE[7][3] = {
	{ 40.0f, 30.0f, 221.82f },
	{ 295.0f, 15.0f, 144.59f },
	{ 180.0f, 50.0f, 67.66f },
	{ 0.0f, 0.0f, 0.0f },
	{ 0.0f, 0.0f, 0.0f },
	{ 0.0f, 0.0f, 0.0f },
	{ 0.0f, 0.0f, 0.0f },
};

// ShaperLightsIG (0x802c2c24): the rig in a race (every state but the front end's 3).
static const float k_shaperIG[7][3] = {
	{ 40.0f, 30.0f, 172.0f },
	{ 295.0f, 15.0f, 123.0f },
	{ 180.0f, 50.0f, 141.0f },
	{ 0.0f, 0.0f, 0.0f },
	{ 0.0f, 0.0f, 0.0f },
	{ 0.0f, 0.0f, 0.0f },
	{ 0.0f, 0.0f, 0.0f },
};

static void light_rig(Model3DLight* out, const float rig[7][3], const float right[3], const float down[3],
	const float fwd[3], const Model3DPointLight* pts, int npts);

void model3d_light_fe(Model3DLight* out, const float right[3], const float down[3], const float fwd[3]) {
	light_rig(out, k_shaperFE, right, down, fwd, NULL, 0);
}

void model3d_light_ig(Model3DLight* out, const float right[3], const float down[3], const float fwd[3],
	const Model3DPointLight* pts, int npts) {
	light_rig(out, k_shaperIG, right, down, fwd, pts, npts);
}

// elSetupLights 0x80160c40: the rig's seven, then QueryLightDatabase's lights (at most 11, entry
// 7 on): each from the model towards the light (bNormalize 0x801610f8), its colour bytes x 1.5
// (0x80281608) x the query's falloff (x the spot's cone, spots only); all of them x 1/255.
static void light_rig(Model3DLight* out, const float rig[7][3], const float right[3], const float down[3],
	const float fwd[3], const Model3DPointLight* pts, int npts) {
	if (npts > MODEL3D_MAX_POINT_LIGHTS)
		npts = MODEL3D_MAX_POINT_LIGHTS;
	float dir[7 + MODEL3D_MAX_POINT_LIGHTS][3], col[7 + MODEL3D_MAX_POINT_LIGHTS][4];
	float lum = 0.0f;
	const int n = 7 + npts;
	for (int k = 7; k < n; k++) {
		const Model3DPointLight* p = &pts[k - 7];
		const float l = sqrtf(p->dir[0] * p->dir[0] + p->dir[1] * p->dir[1] + p->dir[2] * p->dir[2]);
		for (int i = 0; i < 3; i++) {
			dir[k][i] = l > 1e-6f ? p->dir[i] / l : 0.0f;
			col[k][i] = p->col[i] * (1.0f / 255.0f);
		}
		col[k][3] = 0.29f * col[k][0] + 0.54f * col[k][1] + 0.17f * col[k][2];
		lum += col[k][3];
	}
	for (int k = 0; k < 7; k++) {
		// SphericalToCartesian(az + 180, 90 - el) (0x80160748), then (-y, -z, x): the rig's
		// direction in the camera's (right, down, forward), turned into the world by the
		// inverse camera rotation.
		const float th = (rig[k][0] + 180.0f) * ((float)M_PI / 180.0f);
		const float ph = (90.0f - rig[k][1]) * ((float)M_PI / 180.0f);
		const float d[3] = { cosf(th) * sinf(ph), sinf(th) * sinf(ph), cosf(ph) };
		const float v[3] = { -d[1], -d[2], d[0] };
		float w[3], wl = 0.0f;
		for (int i = 0; i < 3; i++) {
			w[i] = v[0] * right[i] + v[1] * down[i] + v[2] * fwd[i];
			wl += w[i] * w[i];
		}
		wl = sqrtf(wl);
		for (int i = 0; i < 3; i++)
			dir[k][i] = wl > 1e-6f ? w[i] / wl : 0.0f;
		// The intensity in all three channels, over 255 (0x8028161c); alpha the luminance,
		// 0.29 R + 0.54 G + 0.17 B (0x80281610..), summed over the lights.
		for (int i = 0; i < 3; i++)
			col[k][i] = rig[k][2] * (1.0f / 255.0f);
		col[k][3] = 0.29f * col[k][0] + 0.54f * col[k][1] + 0.17f * col[k][2];
		lum += col[k][3];
	}
	// The exposure (0x801611a8..): x = sum x ExposureK (1, r13-0x6d50), p = 1 + 0.25x + 0.0313x^2
	// + ... (0x80281620..0x80281634), scale 1 - 1/p^4; above MaxLum (2, r13-0x6d4c) the scale is
	// MaxLum / sum instead.
	const float x = lum * 1.0f;
	static const float kp[6] = { 0.249999f, 0.0312576f, 0.00259137f, 0.000171562f, 5.4302e-6f, 6.906e-7f };
	float p = 1.0f, xn = x;
	for (int i = 0; i < 6; i++) {
		p += kp[i] * xn;
		xn *= x;
	}
	float scale = 1.0f - 1.0f / (p * p * p * p);
	if (lum > 2.0f)
		scale = 2.0f / lum;
	memset(out, 0, sizeof(*out));
	for (int k = 0; k < n; k++) {
		for (int ch = 0; ch < 4; ch++)
			col[k][ch] *= scale;
		shLight(out->c, dir[k], col[k]);
	}
	// Irradiance::Normalize (0x801603ec) with SphericalNormalizeRGB 0 and SphericalNormalizeA 1,
	// scale 0.8 (0x803c1954..): the RGB as it is, the alpha to an L2 norm of 0.8.
	float n2 = 0.0f;
	for (int k = 0; k < 10; k++)
		n2 += out->c[k][3] * out->c[k][3];
	if (n2 > 0.0f) {
		const float s = 0.8f / sqrtf(n2);
		for (int k = 0; k < 10; k++)
			out->c[k][3] *= s;
	}
}

// The light in a model's own space, elCloneLightContext's rotation of the coefficients, and
// elSetupEnvMap's eye (0x80160a34): the camera in model space at 2.78 (0x802815dc) from the
// origin; UG1 has no front-end exception to that length. `rot` has the model's axes in the world
// as rows.
static void lightFrame(const float c[10][4], const float rot[3][3], const float origin[3],
		const float camEye[3], float out[10][4], float eye[3]) {
	// p'(n) = p(Rot n): A' = Rot' A Rot, b' = Rot' b, where Rot's column a is rot[a].
	for (int ch = 0; ch < 4; ch++) {
		const float A[3][3] = {
			{ c[1][ch], c[4][ch] * 0.5f, c[5][ch] * 0.5f },
			{ c[4][ch] * 0.5f, c[2][ch], c[6][ch] * 0.5f },
			{ c[5][ch] * 0.5f, c[6][ch] * 0.5f, c[3][ch] },
		};
		float RA[3][3];
		for (int a = 0; a < 3; a++)
			for (int j = 0; j < 3; j++)
				RA[a][j] = rot[a][0] * A[0][j] + rot[a][1] * A[1][j] + rot[a][2] * A[2][j];
		float Ap[3][3];
		for (int a = 0; a < 3; a++)
			for (int b = 0; b < 3; b++)
				Ap[a][b] = RA[a][0] * rot[b][0] + RA[a][1] * rot[b][1] + RA[a][2] * rot[b][2];
		out[0][ch] = c[0][ch];
		out[1][ch] = Ap[0][0];
		out[2][ch] = Ap[1][1];
		out[3][ch] = Ap[2][2];
		out[4][ch] = Ap[0][1] * 2.0f;
		out[5][ch] = Ap[0][2] * 2.0f;
		out[6][ch] = Ap[1][2] * 2.0f;
		for (int a = 0; a < 3; a++)
			out[7 + a][ch] = rot[a][0] * c[7][ch] + rot[a][1] * c[8][ch] + rot[a][2] * c[9][ch];
	}
	float l[3], l2 = 0.0f;
	for (int a = 0; a < 3; a++) {
		l[a] = rot[a][0] * (camEye[0] - origin[0]) + rot[a][1] * (camEye[1] - origin[1]) +
		       rot[a][2] * (camEye[2] - origin[2]);
		l2 += l[a] * l[a];
	}
	const float ll = sqrtf(l2);
	for (int a = 0; a < 3; a++)
		eye[a] = ll > 1e-6f ? l[a] / ll * 2.78f : (a == 2 ? 2.78f : 0.0f);
}

// Turns a texture unit off again, which C3D_TexBind(unit, NULL) cannot on 1 or 2: citro3d 1.7.1's
// TexBind reads tex->param first, to refuse a cube map on those units, so the NULL faults there.
// This stores what TexBind stores past that check: NULL in the unit's slot of __C3D_Context's
// tex[] (+0x118) and the unit's dirty flag, BIT(23 + unit) of its flags (+0x20) -- only when the
// slot holds `bound`, so a citro3d laid out otherwise leaves the unit on rather than writing over
// something else. Copied from NFSU2-3DS 3DS Files/source/model3d.c (model3d_tex_unit_off).
extern u8 __C3D_Context[];
void model3d_tex_unit_off(int unit, const C3D_Tex* bound) {
	sc_forget();
	const C3D_Tex** slot = (const C3D_Tex**)(void*)(__C3D_Context + 0x118) + unit;
	if (*slot != bound)
		return;
	*slot = NULL;
	*(u32*)(void*)(__C3D_Context + 0x20) |= 1u << (23 + unit);
}

void model3d_set_car_env(const C3D_Tex* sphere, const float viewRot[3][3]) {
	s_envTex = sphere;
	if (viewRot)
		memcpy(s_viewRot, viewRot, sizeof(s_viewRot));
}

static void bindLayer(int layer) {
	if (s_bound == BOUND_CAR + layer)
		return;
	s_bound = BOUND_CAR + layer;
	s_stats.binds++;
	C3D_BindProgram(&s_carProg[layer]);
}

// ps_Model mode 7's combiner (0x8000f274), cut into the three passes. CLR0 and CLR1 come in as
// the GameCube stores them (sat(v * 128) / 255), so the TEV's x2 and x4 are retail's own.
static void setLayerTev(int layer) {
	s_stats.tevs++;
	C3D_TexEnv* e = tevStage(0);
	switch (layer) {
	case LAYER_BASE:
		// 2 tex CLR0; alpha 2 A0, A0 = tex.a CLR0.a.
		C3D_TexEnvSrc(e, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
		C3D_TexEnvFunc(e, C3D_Both, GPU_MODULATE);
		C3D_TexEnvScale(e, C3D_Both, GPU_TEVSCALE_2);
		for (int st = 1; st < 6; st++)
			tevStage(st);
		break;
	case LAYER_SPEC:
		// 4 A0 CLR1 (carspec.v.pica's colour is (CLR1.rgb, CLR0.a)): S0 CLR1 tex.a, alpha A0;
		// S1 x CLR0.a x4, alpha x2.
		C3D_TexEnvSrc(e, C3D_Both, GPU_PRIMARY_COLOR, GPU_TEXTURE0, GPU_PRIMARY_COLOR);
		C3D_TexEnvOpRgb(e, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA, GPU_TEVOP_RGB_SRC_COLOR);
		C3D_TexEnvFunc(e, C3D_Both, GPU_MODULATE);
		e = tevStage(1);
		C3D_TexEnvSrc(e, C3D_RGB, GPU_PREVIOUS, GPU_PRIMARY_COLOR, GPU_PREVIOUS);
		C3D_TexEnvOpRgb(e, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA, GPU_TEVOP_RGB_SRC_COLOR);
		C3D_TexEnvFunc(e, C3D_RGB, GPU_MODULATE);
		C3D_TexEnvScale(e, C3D_RGB, GPU_TEVSCALE_4);
		C3D_TexEnvSrc(e, C3D_Alpha, GPU_PREVIOUS, GPU_PREVIOUS, GPU_PREVIOUS);
		C3D_TexEnvFunc(e, C3D_Alpha, GPU_REPLACE);
		C3D_TexEnvScale(e, C3D_Alpha, GPU_TEVSCALE_2);
		for (int st = 2; st < 6; st++)
			tevStage(st);
		break;
	default:
		// 4 A0 env lerp(K1, K0, CLR1.a) (carenv.v.pica's colour is (CLR1.a x3, CLR0.a)):
		// S0 K0 CLR1.a, alpha A0; S1 + K1 (1 - CLR1.a); S2 x the sphere map (unit 1, at
		// texcoord1); S3 x A0 x4, alpha x2. The two constants are the batch's (drawLitLayer).
		C3D_TexEnvSrc(e, C3D_RGB, GPU_CONSTANT, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
		C3D_TexEnvOpRgb(e, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_R, GPU_TEVOP_RGB_SRC_COLOR);
		C3D_TexEnvFunc(e, C3D_RGB, GPU_MODULATE);
		C3D_TexEnvSrc(e, C3D_Alpha, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
		C3D_TexEnvFunc(e, C3D_Alpha, GPU_MODULATE);
		e = tevStage(1);
		C3D_TexEnvSrc(e, C3D_RGB, GPU_CONSTANT, GPU_PRIMARY_COLOR, GPU_PREVIOUS);
		C3D_TexEnvOpRgb(e, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_ONE_MINUS_SRC_R, GPU_TEVOP_RGB_SRC_COLOR);
		C3D_TexEnvFunc(e, C3D_RGB, GPU_MULTIPLY_ADD);
		C3D_TexEnvSrc(e, C3D_Alpha, GPU_PREVIOUS, GPU_PREVIOUS, GPU_PREVIOUS);
		C3D_TexEnvFunc(e, C3D_Alpha, GPU_REPLACE);
		e = tevStage(2);
		C3D_TexEnvSrc(e, C3D_RGB, GPU_PREVIOUS, GPU_TEXTURE1, GPU_PREVIOUS);
		C3D_TexEnvFunc(e, C3D_RGB, GPU_MODULATE);
		C3D_TexEnvSrc(e, C3D_Alpha, GPU_PREVIOUS, GPU_PREVIOUS, GPU_PREVIOUS);
		C3D_TexEnvFunc(e, C3D_Alpha, GPU_REPLACE);
		e = tevStage(3);
		C3D_TexEnvSrc(e, C3D_RGB, GPU_PREVIOUS, GPU_PREVIOUS, GPU_PREVIOUS);
		C3D_TexEnvOpRgb(e, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA, GPU_TEVOP_RGB_SRC_COLOR);
		C3D_TexEnvFunc(e, C3D_RGB, GPU_MODULATE);
		C3D_TexEnvScale(e, C3D_RGB, GPU_TEVSCALE_4);
		C3D_TexEnvSrc(e, C3D_Alpha, GPU_PREVIOUS, GPU_PREVIOUS, GPU_PREVIOUS);
		C3D_TexEnvFunc(e, C3D_Alpha, GPU_REPLACE);
		C3D_TexEnvScale(e, C3D_Alpha, GPU_TEVSCALE_2);
		for (int st = 4; st < 6; st++)
			tevStage(st);
		break;
	}
}

static void beginLayer(int layer) {
	bindLayer(layer);
	setLayerTev(layer);
	if (layer == LAYER_ENV) {
		// citro2d leaves its procedural texture (unit 3) on, reading texcoord1 -- the
		// coordinate unit 1 samples here (NFSU2-3DS drawEnv).
		C3D_ProcTexBind(0, NULL);
		C3D_TexBind(1, (C3D_Tex*)s_envTex);
	}
}

// Whether `layer` of batch `b` is drawn: the specular on every batch, as mode 7 adds it to every
// one; the reflection where the strip flags have 0x100 and there is a map (eDataRender::Render
// 0x8025d738).
static bool layerOn(const Batch* b, int layer) {
	if (layer == LAYER_BASE)
		return true;
	if (!s_shineReady)
		return false;
	// NFSUG-3DS (PORT): a layer that adds exactly 0 is skipped (matAdds).
	return layer == LAYER_SPEC ? b->specAdds : (b->envAdds && s_envTex);
}

// One layer's blend, depth and cutout for batch `b`, by its texture's TPK render state: the
// diffuse layer as drawPass has them; the other two add over it at its own depth, weighted by
// the batch's alpha where it blends (the one GameCube pass's sum, blended as one).
static void litState(const Model3D* m, const Batch* b, int layer) {
	const u16 mat = m->mat[b->tex];
	const bool opaque = MAT_BLEND(mat) == MAT_BLEND_OPAQUE;
	const bool z = opaque || MAT_DEPTH(mat);
	if (MAT_USAGE(mat) == MAT_USAGE_PUNCHTHROUGH)
		sc_alpha_test(true, GPU_GREATER, 0x40);
	else
		sc_alpha_test(!z, GPU_GREATER, 0);
	if (layer != LAYER_BASE) {
		sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, opaque ? GPU_ONE : GPU_SRC_ALPHA, GPU_ONE, GPU_ZERO,
			GPU_ONE);
		sc_depth_test(true, GPU_GEQUAL, GPU_WRITE_COLOR);
		return;
	}
	if (opaque)
		sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	else if (MAT_BLEND(mat) == MAT_BLEND_ADDITIVE)
		sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_ZERO, GPU_ONE);
	else
		sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ZERO,
			GPU_ONE);
	sc_depth_test(true, GPU_GREATER, z ? GPU_WRITE_ALL : GPU_WRITE_COLOR);
}

static u32 kColour(const u8 k[3]) {
	return 0xFF000000u | ((u32)k[2] << 16) | ((u32)k[1] << 8) | k[0];
}

static void drawLitLayer(const Model3D* m, const Batch* b, int layer) {
	litState(m, b, layer);
	if (layer == LAYER_ENV) {
		// The material's K0 and K1 (UpdatePlatInfo's plat+0x48/0x4c), TEV constants as bytes.
		const LightMat* L = lightmat_at(b->mat);
		C3D_TexEnvColor(C3D_GetTexEnv(0), kColour(L->k0));
		C3D_TexEnvColor(C3D_GetTexEnv(1), kColour(L->k1));
	}
	drawRange(m, b->tex, b);
}

// One placement's vertex uniforms (model3d_draw_lit's): the MVP, the light's coefficients and
// the eye in the model's space, and TEXMTX1's rotation.
typedef struct {
	C3D_Mtx mvp;
	float sh[10][4];
	float eye[3];
	float envm[3][3];
} LitInst;

static void litInst(LitInst* o, const C3D_Mtx* vp, const float rot[3][3], const float origin[3],
		const float eye[3], const Model3DLight* light) {
	C3D_Mtx model;
	Mtx_Zeros(&model);
	for (int i = 0; i < 3; i++) {
		model.r[i].x = rot[0][i];
		model.r[i].y = rot[1][i];
		model.r[i].z = rot[2][i];
		model.r[i].w = origin[i];
	}
	model.r[3].w = 1.0f;
	Mtx_Multiply(&o->mvp, vp, &model);
	lightFrame(light->c, rot, origin, eye, o->sh, o->eye);
	// TEXMTX1's rotation, PSMTXInvXpose(view x model) (eDataRender::Render 0x8025d874): with
	// no scale, the model-view rotation -- row i the view's axis i in model space.
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 3; j++)
			o->envm[i][j] = s_viewRot[i][0] * rot[j][0] + s_viewRot[i][1] * rot[j][1] + s_viewRot[i][2] * rot[j][2];
}

// The program's uniforms are shared by the three layers' programs (they declare them alike), so
// a placement set once holds across layer changes. NULL: none set yet this draw.
static const LitInst* s_inst;
static void useInst(const LitInst* in) {
	if (in == s_inst)
		return;
	s_inst = in;
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_cMvp, &in->mvp);
	for (int k = 0; k < 10; k++)
		C3D_FVUnifSet(GPU_VERTEX_SHADER, s_cSh + k, in->sh[k][0], in->sh[k][1], in->sh[k][2], in->sh[k][3]);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, s_cEye, in->eye[0], in->eye[1], in->eye[2], 1.0f);
	if (s_shineReady)
		for (int i = 0; i < 3; i++)
			C3D_FVUnifSet(GPU_VERTEX_SHADER, s_cEnvm + i, in->envm[i][0], in->envm[i][1], in->envm[i][2], 0.0f);
}

static void drawLitPass(const Model3D* m, Model3DPass pass, const LitInst* inst, int n) {
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, m->drawVerts ? m->drawVerts : m->verts, NFSC_VERTEX, 3, 0x210);
	bool envUsed = false;
	if (pass == MODEL3D_OPAQUE) {
		// Every opaque batch's diffuse, then every one's specular, then the reflections, each
		// for every placement: three program changes rather than three a batch and placement.
		for (int layer = 0; layer < LAYER_COUNT; layer++) {
			bool begun = false;
			for (int k = 0; k < n; k++) {
				for (int i = 0; i < m->numBatches; i++) {
					const Batch* b = &m->batches[i];
					if (!b->indexCount || MAT_BLEND(m->mat[b->tex]) != MAT_BLEND_OPAQUE || !layerOn(b, layer))
						continue;
					if (!begun) {
						beginLayer(layer);
						begun = true;
						envUsed |= layer == LAYER_ENV;
					}
					useInst(&inst[k]);
					drawLitLayer(m, b, layer);
				}
			}
		}
	} else {
		// Blended: each placement in turn, in the textures' rendering order, then file order,
		// each batch's three layers before the next batch, so each blends over what is under it
		// as the one GameCube pass.
		for (int k = 0; k < n; k++) {
			for (int order = 0; order < 8; order++) {
				for (int i = 0; i < m->numBatches; i++) {
					const Batch* b = &m->batches[i];
					if (!b->indexCount)
						continue;
					const u16 mat = m->mat[b->tex];
					if (MAT_BLEND(mat) == MAT_BLEND_OPAQUE || MAT_ORDER(mat) != order)
						continue;
					useInst(&inst[k]);
					for (int layer = 0; layer < LAYER_COUNT; layer++) {
						if (!layerOn(b, layer))
							continue;
						beginLayer(layer);
						envUsed |= layer == LAYER_ENV;
						drawLitLayer(m, b, layer);
					}
				}
			}
		}
	}
	if (envUsed)
		model3d_tex_unit_off(1, s_envTex);
	// model3d_draw sets no combiner of its own: put the scene's back.
	sceneTev();
	sc_alpha_test(false, GPU_ALWAYS, 0);
	sc_alpha_blend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	sc_depth_test(true, GPU_GREATER, GPU_WRITE_ALL);
}

void model3d_draw_lit_n(const Model3D* m, const C3D_Mtx* vp, int n, const float (*const rots[])[3],
		const float* const origins[], const float eye[3], const Model3DLight* light, Model3DPass pass) {
	sc_forget();
	if (!m || !m->lit || !s_carReady || !light || n <= 0)
		return;
	if (pass == MODEL3D_BLENDED && !m->anyBlended)
		return;
	if (n > MODEL3D_LIT_MAX)
		n = MODEL3D_LIT_MAX;
	s_stats.lits++;
	LitInst inst[MODEL3D_LIT_MAX];
	for (int k = 0; k < n; k++)
		litInst(&inst[k], vp, rots[k], origins[k], eye, light);
	bindLayer(LAYER_BASE);
	s_boundMat = -1;
	s_inst = NULL;
	drawLitPass(m, pass, inst, n);
	s_inst = NULL;
}

void model3d_draw_lit(const Model3D* m, const C3D_Mtx* vp, const float rot[3][3], const float origin[3],
		const float eye[3], const Model3DLight* light, Model3DPass pass) {
	const float (*const rots[1])[3] = { rot };
	const float* const origins[1] = { origin };
	model3d_draw_lit_n(m, vp, 1, rots, origins, eye, light, pass);
}
