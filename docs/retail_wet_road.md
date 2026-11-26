# Retail wet-road reflection (GC Speed.elf)

NFSUG-3DS research notes for the Tracks row's "wet roads" (TASKS.md #56). Everything below is
from Speed.elf (Ghidra on SpeedPS.elf). Ported 2026-11-25 (see "Port" at the end).

## Summary

The shiny road is a **screen-space planar reflection**. Each frame, view 4 (player 1) renders a
second picture **from the same camera** into a small render target: the scenery marked for
reflections, the light flares, and the cars **flipped upside down about their own ground**. That
picture is captured as a texture (cCaptureBuffer DAT_802e6160, player 2 0x802e6180). Then every
road mesh (eSolid flag 0x40) samples it at its own screen position and blends it in by the road
texture's alpha.

## Frame order (eDisplayFrame 0x8000474c)

- `uVar12 = view mode != 3` (not split screen) is stored to r13-0x6af0 (DrawFancyCarShadow),
  r13-0x7f68 (scenery in the reflection), r13-0x6ae4 (cars in the reflection, read by
  RenderCarReflections). r13-0x7f6c enables the whole reflection pass (sdata defaults:
  EnableRoadSpecular 1, DrawCarsReflections 1).
- Views 4 / 5 (player 1 / 2 reflection): epInitViews 0x800035f4 gives them render targets 6 / 7,
  **Player1Camera / Player2Camera** (the same camera as views 1 / 2) and
  `eView +0x100 = &Player1ReflectionProjection` / Player2's.
- Each view: C_MTXLightPerspective(fovy, aspect, 0.5, -0.5, 0.5, 0.5) -> the reflection
  projection (DAT_80266564 = 0.5, DAT_80266568 = -0.5): clip space to texture space, so a point's
  texcoord is where it lands on the screen.
- CalculateViewMatricies (0x800117cc / CreateViewMatricies 0x800056c4): views 4..5 take the far
  plane DAT_80266570 (450?; DAT_80266564.. = 0.5, -0.5, 0, 450, 60) -- check the order.
- view 1 +0x108 = view 4, view 2 +0x108 = view 5 (and +0x104 = the headlight views 8 / 9).
- Scenery culling for views 4..5 with flag 0x800 (SetupSceneryCullInfo): only scenery marked for
  reflections.
- The reflection pass, per player view 4 + i (if r13-0x7f6c, the view on, its target set):
  eSetCurrentRenderTarget; GXSetProjection(view +0x40); StuffScenery (if r13-0x7f68);
  RenderFrontEndMiniWorld; eRenderWorldLightFlares(view, 2 = reflection); RenderFlares(view, 1);
  **RenderCarReflections**; RenderFrontEndCars; RenderFEFlares(view, 1);
  RenderFlaresFrontEndMiniWorld; CaptureEFB(&buffer[i], 1, 0, 4).
- Then the main views draw as usual.

## RenderCarReflections 0x801756a8

- Needs r13-0x6ae4, game state 6 (DAT_803067ec) and no streaming loading screen.
- The view's player (view != 4 -> player 2). With no NIS camera, the Player's +0x60 == 0, and the
  camera mover not type 2 / 4 (Player +0x25c +8): **only that player's car** at LOD 3 (D);
  otherwise every car at LOD 2, the player's at LOD 1.
- Per car that ShouldCarBeRendered passes: GetRenderingWheelAndBrakeMatrices; the matrix is
  Car +0x8c (or +0x4bc when the view's bit is set in Car +0x50c); if Car +0x3c8 < 3, it is
  multiplied by a z-negating identity (scale z by -1); else the z row (+0x20..+0x28) is negated.
  Position Car +0x4c (or +0x4fc). CarRenderInfo::Render(... flags 0x401, LOD, ...).

## The road side (epRenderStrips 0x80006100, eDataRender::Render 0x8025d738, ps_Model 0x8000f274)

- A solid with flag 0x40 (eSolid header +2) gets a texture matrix:
  `view(+0x108)->+0x100 (the reflection projection) x (model x view)` (PSMTXConcat), loaded
  as GX tex matrix 0x24 (TEXMTX2).
- eDataRender::Render: for flag 0x40 with r13-0x7f6c set, texture 1 = the capture
  (DAT_802e6160 player 1, 0x802e6180 player 2); materials of type 10..15 use psReplaceNoAlpha
  instead; with the +0x14 & 0x200 (headlight) flag, ps model 0xf, else **ps model 2**.
- ps_Model 2 (TEV):
  - texgen 0: the road UV; texgen 1: GX_TG_MTX3x4 of the position through TEXMTX2 (projective).
  - stage 0: color = tex0 x ras (scale 1); alpha = tex0.a x 0.5 (op scale 3 = divide by 2).
  - stage 1: color = prev + (1 - a) x prev + a x tex1, a = stage 0's alpha, i.e.
    `out = road x (2 - a) + reflection x a`, a = roadTexAlpha / 2 (0..0.5). Without a
    reflection the road is 2 x tex x ras, as every other model (scale 2).
- So the road texture's **alpha is the wetness**: 0 dry, 255 half reflection.

## Port notes (3DS)

- The reflection render: the same view-projection, a small target (for example 200 x 120 for the
  400 x 240 top screen), reflection-flagged scenery + light flares + flipped cars.
- The road: PICA200 does projective texturing only on texture unit 0 (texcoord0w), so the
  capture goes on unit 0 and the road texture on unit 1 for flag-0x40 batches.

## Port (2026-11-25)

- PC data: the reflection view's models are SceneryInfo NameHash[4] (L1RA: 2,422 infos, 14,005
  instances -- barriers, fences, streetlights, palms, light strings, walls). The wet-road solid
  flag is the part record's +0x0c word bit 0x00400000 (102 of 125 *ROAD* solids; a few crowd /
  flag-person solids carry it too, with alpha-less textures). Road textures (RDP_ROADSTRIP_*,
  ARC_SIDEWALK_*) have alpha 0..221, mean ~40: about 8% reflection on average.
- tools/track_pack.py: runs 3..5, ROAD_FLAG 0x80000000, the wet textures' alpha kept.
- racescene.c: the picture (128 x 256 RGB565, GPU_TEX_PROJECTION, depth 24); trackworld.c
  trackworld_draw_reflection; carrender.c carrender_draw_reflection; model3d.c drawWet with
  wetroad.v.pica. RenderFlares(view, 1) is in (flares.c FLARE_VIEW_REFLECT: P's z -> 2g - z with g
  the car's ground, D z negated, the quad's z x reflectionStretch 10 at 0x803c1920).
  eRenderWorldLightFlares(view, 2) too (worldflares.c): the streetlights' glow mirrored in the
  road under each one (the ground found once at load).
