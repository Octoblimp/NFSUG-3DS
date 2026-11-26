// PORT: the FFN fonts' glyphs, repacked for the front end's mip levels.
//
// Every shipped font atlas packs its glyphs 1 texel apart. The front end's textures get two
// box-filtered mip levels (texpack.c fe_mip_levels, TASKS.md #88) because the 640 x 480 canvas
// is drawn at half size; menu text ends up at about a third of its atlas size, so the 3DS GPU
// reads levels 1 and 2, where one texel covers 2 x 2 / 4 x 4 of the atlas -- the neighbouring
// glyphs blended into every glyph's edges. Narrow glyphs (I, l, i, f, t) are mostly edge: on
// hardware they came out as broken blocks with gaps beside them (the user's photos,
// 2026-11-26). Azahar didn't show it.
//
// fontatlas_glyph builds a second atlas per font the first time it is drawn: each glyph on a
// 4-texel grid with at least one empty 4 x 4 block around it, so no mip level (and no bilinear
// read at its edge) reaches another glyph. Built from the uploaded page's level 0, so the
// page's own texture and the draw code's metrics stay as they are.
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "ffn.h"

// The repacked texture and glyph g's place in it (atlas pixels), for font f whose page is
// `page` (the texture find_image gave). False when the repack could not be made (no memory,
// not RGBA8): draw from the page as before.
bool fontatlas_glyph(const FfnFont* f, const C3D_Tex* page, const FfnGlyph* g, C3D_Tex** tex,
	u16* u, u16* v);

// Frees every repacked atlas (with the texture cache, on a screen change).
void fontatlas_free_all(void);
