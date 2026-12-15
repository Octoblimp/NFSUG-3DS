// model3d -- .nfsc scene models (TASKS.md #93).
//
// New for NFSUG-3DS. It reads NFSU2-3DS's .nfsc v3 container (NFSU2-3DS 3DS Files/source/
// model3d.h has the format; tools/scene_pack.py here writes it from FrontB's solids) and draws
// it the way NFSU2-3DS's model3d.c draws a front-end room: scene.v.pica (copied from NFSU2-3DS)
// passes the baked vertex colour through, and the TEV gives texture x colour x 2. A lit model
// (a car, tools/car_pack.py) goes through carsh.v.pica instead: retail's per-vertex harmonics
// light (#93 stage 2), with carspec.v.pica's specular and carenv.v.pica's reflection added over
// it (#93 stage 3). NFSU2-3DS's 7,000-line module also carries the streamed world, headlights
// and reflections, which this port does not have yet.
//
// File layout (little-endian):
//   header 0x40: "NFSC", version 3, numTex, numBatches, numVerts, numIndices, bboxMin[3],
//                bboxMax[3], texBlobOffset, texBlobSize, shading (1 = baked, 0 = lit),
//                lodSplit (0)
//   TexEntry x numTex   { u32 hash; u16 w, h; u16 fmt (bits 0-7 0 RGB565 / 1 RGBA4444 /
//                         2 RGBA8 (NFSUG-3DS, car textures), bits 8-11 mip levels below 0);
//                         u16 mat; u32 blob offset }
//   Batch x numBatches  { u32 firstIndex, indexCount; s32 texIndex (-1 none); u32 flags }
//                       (a lit model's texIndex is an s16 index in its low half and the
//                       subset's strip flags in its high half; 0x100 turns the reflection on)
//   Vertex x numVerts   { f32 pos[3], colour[3], uv[2] }   (V already negated for the PICA;
//                         a lit model has its normal where the colour goes)
// A lit model's batch `flags` is the bStringHash of its eLightMaterial (lightmat.h).
//   u16 indices, padded to 4 bytes; then the texture blob (PICA-tiled, mips after each level 0)
// `mat` is the texture's TPK render state: blend (bits 0-1: 0 opaque, 1 alpha, 2 additive),
// alpha usage (bits 2-3: 1 punch-through), depth write (bit 4), rendering order (bits 5-7).
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

typedef struct Model3D Model3D;

// Loads the shader. Call once after C3D_Init.
bool model3d_init(void);

Model3D* model3d_load(const char* path);
// The same, from `size` bytes in memory (the caller keeps them); `path` only names it in the log.
Model3D* model3d_load_mem(const char* path, const u8* d, size_t size);
// NFSUG-3DS: the same for a model whose texture entries may point into `texFrom` (blob offset
// 0xFFFFFFFF: carbuild's lower LODs, which share their LOD A model's textures). Free it before
// `texFrom`.
Model3D* model3d_load_mem_shared(const char* path, const u8* d, size_t size, const Model3D* texFrom);
// NFSUG-3DS: the same with a tag per file batch (`tags` NULL or `ntags` short: 0). Batches with
// different tags are never drawn as one, so model3d_set_tag_texture can swap a tag's texture.
Model3D* model3d_load_mem_tagged(const char* path, const u8* d, size_t size, const Model3D* texFrom,
                                 const u8* tags, int ntags);
// Draws tag `tag`'s batches with `t` (the caller keeps it alive) in place of their own; NULL
// gives them their own back. Returns how many drawn batches have the tag.
int model3d_set_tag_texture(Model3D* m, u8 tag, const C3D_Tex* t);
void model3d_free(Model3D* m);

// NFSUG-3DS (#104, crowd.c): the model's vertex pool (linear: numVerts x 32 bytes, pos[3], normal
// or colour[3], uv[2]) and its count. model3d_use_pool points the model's draws at another pool of
// that layout (a skinned person's own copy), NULL its own again; the draws record the address, so
// a pool may change between draws of one frame but must live until the frame is done.
void* model3d_pool(const Model3D* m, int* numVerts);
void model3d_use_pool(Model3D* m, void* pool);

// Batches whose texture is missing from the pack (drawn as nothing; logged at load).
int model3d_missing_batches(const Model3D* m);

typedef enum { MODEL3D_OPAQUE, MODEL3D_BLENDED } Model3DPass;

// Binds the scene program and its fixed state; call before a run of model3d_draw calls. The
// caller restores its own state afterwards (C2D_Prepare for citro2d).
void model3d_begin(void);
// model3d_begin's state again without its tick of the texture animations: after another pass
// (trails.c's quad) has bound its own program and state mid-frame.
void model3d_resume(void);
// Draws one pass of `m` with `mvp` (projection x view x model).
void model3d_draw(const Model3D* m, const C3D_Mtx* mvp, Model3DPass pass);
// NFSUG-3DS (#67): the same for only the batches in [lo0, hi0) and [lo1, hi1) -- a track
// section's always run and its race direction's run (trackworld.c).
void model3d_draw_runs(const Model3D* m, const C3D_Mtx* mvp, Model3DPass pass, int lo0, int hi0,
	int lo1, int hi1);
int model3d_num_batches(const Model3D* m);
// NFSUG-3DS: the same for the `n` batches in `list`, ascending (trackworld.c's LOD groups).
void model3d_draw_list(const Model3D* m, const C3D_Mtx* mvp, Model3DPass pass, const u16* list, int n);
// Holds the texture animations' clock (the race's pause menu), or lets it run again.
void model3d_pause_anims(bool paused);
// NFSUG-3DS (#56): the wet road (docs/retail_wet_road.md). While set, an unlit model's batches
// flagged as wet road (tools/track_pack.py ROAD_FLAG) draw ps_Model 2: road x (2 - a) +
// reflection x a, a = the road texture's alpha / 2, the reflection picture `refl` (a projection-
// mode texture drawn with the same projection x view) sampled at s = st[0] x + st[2] w,
// t = st[1] y + st[3] w of the clip position. NULL: dry (every batch as before).
void model3d_set_wet(C3D_Tex* refl, const float st[4]);
// Wet batches drawn since the last take.
u32 model3d_wet_take(void);
// NFSUG-3DS (#100, HEADLIGHTS; docs/retail_headlights.md): the player's headlight. `beam` (a 2-D
// texture; a projection-mode copy is kept) falls where rows (s, t, q) of a world position put
// it, s / q and t / q, times `rgb` (0x00BBGGRR); `fade` (x, y, z) =
// clamp(q x) x clamp(z - q y). NULL beam: off.
void model3d_set_headlight(const C3D_Tex* beam, const float rows[3][4], const float fade[3], u32 rgb);
// The opaque batches of `list` again, the headlight added (ONE / ONE at the world's depth):
// texture x beam x rgb x 2 x fade. After the world's opaque pass. Nothing while it is off.
void model3d_draw_headlight_list(const Model3D* m, const C3D_Mtx* mvp, const u16* list, int n);
// Batches lit since the last take.
u32 model3d_headlight_take(void);
// Fills the bound target with `rgba` (0xAABBGGRR) and its depth with the far end, drawn (no GX
// fill). Between model3d_begin/_end.
void model3d_clear(u32 rgba);
// The same with one colour for every vertex: texture x `rgba` (0xAABBGGRR, RGB and alpha both;
// the caller folds in psModulate's 2 x and its clamp), as the car's neon grid is drawn.
void model3d_draw_tinted(const Model3D* m, const C3D_Mtx* mvp, Model3DPass pass, u32 rgba);
// The light a lit model is drawn in: an eLightContext's ten RGBA harmonics coefficients in the
// world, basis 1, x2, y2, z2, xy, xz, yz, x, y, z.
typedef struct {
	float c[10][4];
} Model3DLight;

// elSetupLights (Speed.elf 0x80160c40) in the front end: the ShaperLightsFE rig, which is
// camera-relative, so it needs the camera's right, down and forward axes in the world. FrontB
// has no light packs, so the rig is the whole light.
void model3d_light_fe(Model3DLight* out, const float right[3], const float down[3], const float fwd[3]);

// One of QueryLightDatabase's lights for elSetupLights: `dir` from the model to the light (any
// length), `col` its colour bytes x 1.5 x its falloff (x a spot's cone), 0..255 scale.
typedef struct {
	float dir[3];
	float col[3];
} Model3DPointLight;
#define MODEL3D_MAX_POINT_LIGHTS 11
// elSetupLights in a race: the ShaperLightsIG rig (camera-relative, as model3d_light_fe) and the
// track's lights near the model (tracklights.c).
void model3d_light_ig(Model3DLight* out, const float right[3], const float down[3], const float fwd[3],
	const Model3DPointLight* pts, int npts);

// Draws one pass of a lit model placed by `rot` (its axes in the world, as rows) and `origin`,
// in `light`, seen from `eye` (the camera, in the world). `vp` is projection x view. Needs
// lightmat_load() first. model3d_draw rebinds the scene program by itself afterwards.
void model3d_draw_lit(const Model3D* m, const C3D_Mtx* vp, const float rot[3][3], const float origin[3],
	const float eye[3], const Model3DLight* light, Model3DPass pass);

// NFSUG-3DS (PORT, performance): model3d_draw_lit for `n` placements of one model (up to
// MODEL3D_LIT_MAX), as n calls draw them, with each layer's program and combiner set once for all
// of them rather than once each (the car's wheels).
#define MODEL3D_LIT_MAX 8
void model3d_draw_lit_n(const Model3D* m, const C3D_Mtx* vp, int n, const float (*const rots[])[3],
	const float* const origins[], const float eye[3], const Model3DLight* light, Model3DPass pass);

// The reflection's sphere map (envmap.c), and the view's rotation -- its right, up and back axes
// in the world, as rows -- for the lit models drawn after it. NULL: no reflection.
void model3d_set_car_env(const C3D_Tex* sphere, const float viewRot[3][3]);

// Turns texture unit `unit` (1 or 2) off when `bound` is the texture there (C3D_TexBind(unit,
// NULL) faults on those units in citro3d 1.7.1). From NFSU2-3DS.
void model3d_tex_unit_off(int unit, const C3D_Tex* bound);

// A texture of `m` by its name hash, or NULL.
const C3D_Tex* model3d_texture(const Model3D* m, u32 hash);

// NFSUG-3DS: the texture animations (TextureAnimPack; tools/track_pack.py's TEXANIM.BIN, `size`
// bytes, copied; NULL clears them). A model loaded after this whose textures are an animation's
// frames draws them animated: UpdateTextureAnimations (Speed.elf 0x80164f50) shows frame i's
// texture with frame (i + f) % n's pixels, f = (int)(fps x seconds) % n. Set it before loading
// the models (and not while another thread loads one).
void model3d_set_tex_anims(const u8* d, size_t size);
int model3d_num_tex_anims(void);

// The front end's flare quads (flares.c): world-space quads under `vp`, each one texture times a
// constant RGBA (0xAABBGGRR), additive, depth-tested without a depth write. Between
// model3d_begin and model3d_end; model3d_flares_end puts the scene combiner and state back.
void model3d_flares_begin(const C3D_Mtx* vp);
void model3d_flare_quad(const C3D_Tex* tex, const float v[4][3], u32 rgba);
void model3d_flares_end(void);

// NFSUG-3DS (Cars): ground decals -- the race's car shadow (carshadow.c) and skids (skids.c).
// Triangle strips (or fans) of `n` world-space vertices, each with its own texcoord (as eAddUV
// gives it: V not yet negated), one texture times a constant RGBA (0xAABBGGRR); with `alpha` (0..1
// per vertex) the alpha is the texture's times that instead of the constant's. Blended SRCALPHA /
// INVSRCALPHA, depth-tested without a write. `eye` (the camera) anchors the vertices for the
// PICA's precision. Between model3d_begin and model3d_end.
void model3d_decal_begin(const C3D_Mtx* vp, const float eye[3]);
void model3d_decal_strip(const C3D_Tex* tex, const float (*v)[3], const float (*uv)[2], const float* alpha,
	int n, u32 rgba, bool fan);
void model3d_decal_end(void);
// NFSUG-3DS (#100): the particles (particles.c). A texture of `m` by hash with its `mat` (the TPK
// render state above), or NULL. Between model3d_begin and model3d_end: begin, then per texture
// model3d_particles_texture (its blend: opaque with the punch-through alpha test, additive or
// alpha) and its quads -- world-space corners, texcoords as eAddUV gives them (V not negated) and
// one colour (0xAABBGGRR) -- then end.
const C3D_Tex* model3d_texture_mat(const Model3D* m, u32 hash, int* mat);
void model3d_particles_begin(const C3D_Mtx* vp, const float eye[3]);
void model3d_particles_texture(const C3D_Tex* tex, int mat);
void model3d_particle_quad(const float v[4][3], const float uv[4][2], u32 rgba);
void model3d_particles_end(void);

// NFSUG-3DS (#63): the HUD track map's polygons (trackmap.c), in the top screen's pixels over the
// race, as eViewPlatInterface::Render (Speed.elf 0x80006770) draws an ePoly in screen space. A
// vertex is its screen position, q (1 / w: the projective Q, 1 for an affine polygon), the
// texcoord already multiplied by q (S, T), and its colour in 0..255 as retail's ePoly bytes (0x80
// is 1: psModulate doubles it). Between a C2D_Flush and a C2D_Prepare: begin binds hudmap.v.pica;
// end forgets model3d's state so its next draw sets it all again.
typedef struct {
	float x, y, q;    // screen pixels (0..width, 0..240), 1 / w
	float s, t;       // texcoord x q (texture space: the C3D_Tex's own 0..1)
	float rgba[4];    // 0..255
} Model3DHudVert;
// alphaBlend: TextureInfo +0x56 (eSetBlendMode 0x80009df8); alphaTest: +0x55 == 1.
// screenW: the bound target's width (400 top, 320 bottom).
bool model3d_hud_begin(float screenW);
void model3d_hud_poly(const C3D_Tex* tex, const Model3DHudVert* v, int n, int alphaBlend, bool alphaTest);
void model3d_hud_end(void);

// NFSUG-3DS (PORT, performance): counts since the last take -- draw calls, lit-program binds,
// lit combiner setups, material uniform changes and model3d_draw_lit calls. Taking them resets
// them. (Timed once, run 12: ~15 us a C3D_DrawElements on Azahar, so the draw count is the cost.)
typedef struct {
	u32 draws, binds, tevs, mats, lits;
	u32 idx;  // indices drawn (3 a triangle): the vertex shader's work
} Model3DStats;
void model3d_stats_take(Model3DStats* out);
// The counts so far, not reset (the race's per-pass log takes differences).
void model3d_stats_peek(Model3DStats* out);

// Puts back citro3d's default blend and alpha test, which citro2d relies on (C2D_Prepare does
// not set them); call after the last model3d_draw, before C2D_Prepare.
void model3d_end(void);
