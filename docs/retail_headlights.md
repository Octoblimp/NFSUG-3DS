# Retail headlight projection (GC Speed.elf, PC Speed.exe)

NFSUG-3DS research notes for the display setting HEADLIGHTS (TASKS.md #100). GameCube names are
from SpeedPS.elf's symbols, the PC addresses are from Speed.exe.

## Summary

The player's headlight is a **projected texture**. A projector view follows the player's car.
Nothing is rendered into it: the scenery the player view draws inside it is tagged, and the
tagged meshes add a beam texture, projected from that view, to their baked light.

## The projector (eView 8 / 9; the PC's view 7)

- epInitViews 0x800035f4: view 8 = Player1HeadlightCamera, render target 3, on (+8 = 1),
  `+0x100 = &Player1HeadlightProjection`. View 9 is player 2's and is off.
- eDisplayFrame 0x8000474c, per view: for view 8 / 9, eUpdateHeadlightCamera(view, player) and then
  C_MTXLightPerspective(view +0x1c, view +0x10c, 0.5, -0.5, 0.5, 0.5) into the projection.
  The player views' +0x104 point at views 8 / 9.
- eUpdateHeadlightCamera 0x80004300 (game state 6, no streaming loading screen; the car is the
  player's, from GetDriverNumber / GetCarByNumber):
  - eye = Car +0x4c (its position) + 2 x row +0x8c (forward) + 4.0 (DAT_80266550) x row +0xac (up);
  - look along the forward row, its z lowered by 0.8 (DAT_8026655c), normalised, with world up
    (0, 0, 1);
  - camera +0xc4 (FOV) 0x390a (80.2 degrees), +0xbc near 1.0 and +0xc0 far 100.0 (DAT_80266558 / _60).
  - In the front end (state 3) the FE car's own rows instead.
- PC: 0x408f00 adds view 7 to the frame only when HEADLIGHTS (0x700e80) != 0 (the env views need
  ENVMAP 0x700e74, the reflection ROADREFLECTION 0x700e90).

## Tagging

- eTagHeadlightCallback 0x800042f0 sets `SceneryDrawInfo +8 -> +0x2e = 0x200`. The player view's
  pass calls CallbackScenery(view 8's cull info, callback) right before its StuffScenery, so the
  tag lands on the instances that both views draw.
- PC: 0x409580 calls 0x4468a0 (it walks the view's draw infos) with 0x409090 when HEADLIGHTS != 0.

## Shading (eDataRender::Render 0x8025d738, ps_Model 0x8000f274)

- epRenderStrips 0x80006100 (flag 0x200): the texture matrix `view(+0x104)->+0x100 (projection)
  x (the headlight view's matrix x model)`.
- Render: textures 1 = r13-0x7f90 (HEADLIGHTS2), 2 = r13-0x7f88 (HEADLIGHTFADE), both from
  eFixUpTablesPlat 0x80003f60. tex matrices 0x24 and 0x27 = that matrix. ps model 0x10, or
  0xf on a wet road (that adds the road reflection's stage).
- ps_Model 0x10:
  - stage 0: beam (texgen 0x24, map 1) x konst = headlight_red/green/blue 0x803c0a00
    = (164, 164, 192);
  - stage 1: ras + fade texture (texgen 0x27, map 2) x stage 0;
  - stage 2: diffuse x stage 1, x 2;
  - alpha: the diffuse's.
- So the light is **added to the baked vertex colour before the usual 2x**.
- PC: 0x40c910 switches a mesh flagged 0x200 to the shader tables at 0x706818, or 0x706798 when
  ROADREFLECTION is on. The PC's data has GLOBALB's **HEADLIGHTS** (128 x 64, opaque, a beam on
  black) and neither HEADLIGHTS2 nor HEADLIGHTFADE. The hash 0x28eefa9c is in a table at
  0x77e4b4, which nothing references directly.

## Port (2026-11-28)

- racescene.c headlight_set builds the projector from the player's car each draw (the numbers
  above) and hands model3d the beam's rows (s, t, q) and trackworld the projector's six planes.
- trackworld.c lod_list_at: a player-view group whose box is inside those planes also goes to
  the section's headlight list (the tag).
- After the opaque pass, model3d_draw_headlight_list draws those batches again with
  headlight.v.pica and adds the light ONE / ONE at the world's depth (GPU_GEQUAL): texture x
  beam x rgb x 2 x fade. This equals the GC's `diffuse x (ras + L) x 2` split in two.
- The beam is GLOBALB's HEADLIGHTS, packed into FE_FLARES.NFSC by tools/scene_pack.py.
- PORT (not traced):
  - the FOV is taken as the horizontal one, with the beam 4:3 (view +0x10c);
  - the fade stands in for HEADLIGHTFADE: full from 2 m to 70 m along the beam, 0 at 0 m and
    at 100 m;
  - the extra pass costs about 90 batch draws a view on the Downtown circuit (Azahar).
