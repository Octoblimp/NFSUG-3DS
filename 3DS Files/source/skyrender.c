// skyrender -- SkyRender.cpp (Speed.elf, the GameCube debug build). New for NFSUG-3DS.
//
// - NotifySkyLoader 0x80177220 (TrackStreamer::Service 0x800440c8, once the sky's section is
//   in): SkyInitModel 0x80177054 for SkydomeModel (0x8034c190) with the SKYDOME solid 0xbe43edbb,
//   and for SkydomeEnvmapModel (0x8034c1e8) with 0x72923c81. SkyInitModel: eFindSolid, eModel::Init,
//   the local-to-world matrix from FindSceneryInstance's rotation (s16 x 1/8192) and position, then
//   UnInit of the SceneryInfo's models -- the scenery pass never draws the sky (LoaderScenery
//   skips both hashes too).
// - StuffSky 0x801772c0: for the player views (1..3), DrawSky set: Render(SkydomeModel, its
//   matrix); for the envmap views (10..15), the envmap model. eDisplayFrame 0x80004fc0 calls it
//   after the fog setup and before StuffScenery, then flushes the texture buckets.
// PORT: tools/track_pack.py bakes the SKYDOME at its instance's matrix into SKY_<race>.nfsc, with
// the race's own TEX<race>TRACK.BIN sky textures, so the model draws with the camera's matrix.
// The envmap model 0x72923c81 is in no PC file: racescene.c's env faces draw this sky dome (PORT).
#include "skyrender.h"

#include <stdarg.h>
#include <stdio.h>

#include "dbglog.h"
#include "model3d.h"

static Model3D* s_sky;

static void slog(const char* fmt, ...) {
	char b[300];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("skyrender: ", b);
}

bool skyrender_load(const char* gameDir, const char* stream, int race) {
	skyrender_free();
	char path[300];
	snprintf(path, sizeof(path), "%s/TRACKS/%s/SKY_%d.nfsc", gameDir, stream, race);
	s_sky = model3d_load(path);
	if (!s_sky) {
		slog("%s missing (tools/stage.py packs it) -- no sky", path);
		return false;
	}
	slog("SKY_%d: the sky dome (SkyInitModel 0xbe43edbb), %d batches", race, model3d_num_batches(s_sky));
	return true;
}

void skyrender_free(void) {
	model3d_free(s_sky);
	s_sky = NULL;
}

void skyrender_draw(const C3D_Mtx* vp) {
	if (!s_sky)
		return;
	for (int pass = MODEL3D_OPAQUE; pass <= MODEL3D_BLENDED; pass++)
		model3d_draw(s_sky, vp, (Model3DPass)pass);
}
