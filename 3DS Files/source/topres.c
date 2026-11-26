// PORT: the top screen's resolution (Auto 800 x 240 / 400 x 240, #100). See topres.h.
#include "topres.h"

#include <stdio.h>
#include <citro2d.h>

#include "dbglog.h"
#include "display.h"

static C3D_RenderTarget* s_top;
static bool s_wide;        // the target and the screen are 800 wide now
static bool s_stereo;      // what stereo_set asked for
static bool s_supported;   // not an Old 2DS
static bool s_failed;      // no VRAM for the wide buffers: stay at 400

static void tlog(const char* msg) {
	dbglog_line("topres: ", msg);
}

void topres_init(C3D_RenderTarget* top) {
	s_top = top;
	u8 model = 0;
	s_supported = true;
	if (R_SUCCEEDED(cfguInit())) {
		if (R_SUCCEEDED(CFGU_GetSystemModel(&model)) && model == CFG_MODEL_2DS)
			s_supported = false;
		cfguExit();
	}
	char b[96];
	snprintf(b, sizeof b, "model %u -- %s", model, s_supported ? "800 x 240 available" : "Old 2DS, 400 x 240 only");
	tlog(b);
}

bool topres_wide_supported(void) {
	return s_supported;
}

int topres_scale(void) {
	return s_wide ? 2 : 1;
}

// The target's buffers, `h` (400 or 800) along the screen's width.
static bool set_buffers(int h) {
	C3D_FrameBuf* fb = &s_top->frameBuf;
	if (fb->colorBuf)
		vramFree(fb->colorBuf);
	if (fb->depthBuf)
		vramFree(fb->depthBuf);
	fb->colorBuf = fb->depthBuf = NULL;
	void* c = vramAlloc(C3D_CalcColorBufSize(240, h, GPU_RB_RGBA8));
	void* d = vramAlloc(C3D_CalcDepthBufSize(240, h, GPU_RB_DEPTH24_STENCIL8));
	if (!c || !d) {
		if (c)
			vramFree(c);
		if (d)
			vramFree(d);
		return false;
	}
	C3D_FrameBufAttrib(fb, 240, (u16)h, false);
	C3D_FrameBufColor(fb, c, GPU_RB_RGBA8);
	C3D_FrameBufDepth(fb, d, GPU_RB_DEPTH24_STENCIL8);
	return true;
}

void topres_frame_begin(void) {
	if (!s_top)
		return;
	const bool want = s_supported && !s_failed && !s_stereo && GFX(RES) != DISPLAY_RES_400;
	if (want == s_wide)
		return;
	char b[128];
	if (want) {
		gfxSet3D(false);
		if (set_buffers(800)) {
			gfxSetWide(true);
			s_wide = true;
			snprintf(b, sizeof b, "800 x 240 (Auto, 3D off); VRAM free %lu", (unsigned long)vramSpaceFree());
		} else {
			s_failed = true;
			if (!set_buffers(400))
				tlog("cannot get the 400 x 240 buffers back -- the top screen is lost");
			snprintf(b, sizeof b, "no VRAM for 800 x 240 (free %lu) -- staying at 400 x 240",
			         (unsigned long)vramSpaceFree());
		}
	} else {
		gfxSetWide(false);
		s_wide = false;
		if (!set_buffers(400))
			tlog("cannot get the 400 x 240 buffers -- the top screen is lost");
		gfxSet3D(s_stereo);
		snprintf(b, sizeof b, "400 x 240 (%s)", s_stereo ? "3D on" : GFX(RES) == DISPLAY_RES_400 ? "chosen" : "unsupported");
	}
	tlog(b);
}

void topres_set_stereo(bool on) {
	s_stereo = on;
	if (!s_wide)
		gfxSet3D(on);
	// Wide: topres_frame_begin leaves it, then turns 3D on.
}

// citro2d's scene for a target is its framebuffer's size: on the wide target that would be an
// 800-wide scene. Every 2-D draw keeps the 400-wide one.
void __real_C2D_SceneSize(u32 width, u32 height, bool tilt);
void __wrap_C2D_SceneSize(u32 width, u32 height, bool tilt) {
	if (s_wide && tilt && width == 240 && height == 800)
		height = 400;
	__real_C2D_SceneSize(width, height, tilt);
}
