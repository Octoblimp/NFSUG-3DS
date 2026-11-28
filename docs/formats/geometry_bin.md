# UG1 solids (`GEOMETRY.BIN`, track streams, FrontB) vs NFSU2's `geometry-bin.md`

TASKS.md #23. The NFSU2-3DS reference is its `docs/formats/geometry-bin.md` (UG2's PC data,
SPEED2.EXE). The readers here are `tools/scene_pack.py` parse_solids (shared by
`tools/car_pack.py`, `tools/track_pack.py`) and `tools/crowd_pack.py` skinned_solids (the
skinned meshes); on the 3DS, `3DS Files/source/carbuild.c` parse_solid reads the same layout.

Survey (2026-11-28) over every UG1 PC file that has a SolidList: the 46 `Cars/*/GEOMETRY.BIN`,
the non-empty `Tracks/STREAM*.BUN`, the TRACKB `.lzc`s, and the FrontEnd / Global packs (103
files). There are 19,655 solids (cars 10,532, tracks 9,066, front end 57), and every solid has a
mesh. GameCube names are from Speed.elf: InternalLoaderSolidChunks 0x8015d20c and
InternalLoaderSolidHeaderChunks 0x8015cecc.

## Same as UG2

- The tree: 0x80134000 holds 0x80134001 (the list header) and one 0x80134010 per solid. A solid
  holds 0x134011 (the part record), 0x134012 (texture slots), 0x134013 (light material slots)
  and 0x80134100 (the PC mesh). The mesh holds 0x134900 (header), 0x134B01 (vertex buffer),
  0x134B02 (60-byte subsets) and 0x134B03 (u16 triangle-list indices). There are no strips
  anywhere.
- The leaves' data sit at their end, after a run of 0x11 filler. 0x00000000 chunks between
  solids are padding.
- The mesh header: +0x10 subset count, +0x24 triangle count, +0x34 vertex count. The triangle
  count, not the leaf size, gives the indices: the index leaf is padded.
- Subset (60 bytes): +0x0c index count, +0x1c texture slot (into 0x134012), +0x34 first index,
  +0x38 flags. UG1 also uses +0x20, the light material slot (into 0x134013).
- 0x134012 / 0x134013 hold 8-byte records {hash, 0}; the pointer is filled at load.
- The vertex formats:
  - 24 bytes (pos3, D3DCOLOR, uv2) for scenery and the front end. The RGB is the baked light
    and 0x80 means 1.0. Scenery alpha is a class, not opacity: the track streams use 181
    values, mostly 255, 63 and 128.
  - 36 bytes (pos3, normal3, D3DCOLOR, uv2) for cars.
  - 60 bytes for skinned meshes (pos, normal, colour, bone weights / indices, uv). These are the
    track streams' CROWD_* and other people: 730 meshes. crowd_pack.py reads them as NFSU2-3DS's
    crowd does.
- bStringHash (h * 33 + c from 0xFFFFFFFF) keys solids, textures and light materials.

## Different in UG1

| What | UG2 (NFSU2-3DS doc) | UG1 |
|---|---|---|
| 0x134011 part record | 192 bytes | **176**: the leaf's last 176 bytes. Leaves are 176..192 with the filler. |
| Part name | +0xa4, char[28] | **+0x94**, char[28]: cut at 27 characters, so car LODs collide (`..._LEFT_SIDE_MIR`). car_pack keys solids by hash. |
| Part record fields | +0x10 hash, +0x20/+0x30 bbox, +0x40 matrix | the same; also +0x0c flags (0x400013 on cars and wet road, 0x13 on scenery; 0x00400000 is the GC's 0x40, the wet road: track_pack.py ROAD_FLAG) |
| Car vertex D3DCOLOR | constant 0xFF000000 | 0xFFFFFFFF on most (1.52 M vertices), 0xFF000000 (466 k), a few greys; alpha 255 (and 254 on 268). **Unused**: cars are lit from the normal. |
| 0x134004 | a 24-byte table, counted by 0x134002 | present in only 41 lists (cars); 0x134002 is 128 bytes (144 in 2) |
| Normal smoothing | not seen | 0x134017 (12 bytes), 0x134018 (8-byte records), 0x134019 (12-byte records) on 5,924 car solids (body panels' LODs A..C, bumpers, lights, mirrors). eSolid +0x84 points at them; SmoothNormals 0x8015cac4 reads them. **Not packed**: retail's eSmoothNormals result is dropped on the PC and the GC's SetSmoothVertex 0x8001117c is empty (car_pack.py's docstring). |
| 0x13401a markers | the attachment table | the same: 0x50 records, a hash at +0 and a 4x4 at +0x10 (2,645 solids). Car flares and attachment points: car_pack.py. |
| 0x13401b | -- | the GC loader takes a u16 table at eSolid +0x90; no PC file has one. |

## Bad meshes

Four solids' headers claim more than their leaves hold. parse_solids `bad=` and carbuild.c
parse_solid skip them, as the PC's loader would draw nothing useful from them:

- SUPRA_STYLE02..04_HEADLIGHT_C: LOD C. The part falls back to the next GEOMETRY.BIN.
- L1RX's TRN_GUARDRAIL_01: it claims 0xffffb004 vertices, and its instances are counted missing.

## Textures

Car slots and the TPK layout are covered by `docs/formats/frontend_formats.md` (#22) and
car_pack.py: UG1 has no `WINDOW2_*` slots, and its texture names are cut as UG2's are. Track
TPKs sit in the stream sections next to their SolidLists (`docs/formats/track_world.md`).

## Result

Every UG1 solid in the PC data parses with the readers above, apart from the four bad meshes. No
other chunk type appears under 0x80134010 or 0x80134100. #23 is closed.
