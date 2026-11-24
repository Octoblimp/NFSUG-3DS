# The car part database (GlobalB chunk 0x80034602)

Every car part the game knows about: body kits, wheels, paints, vinyls, decals, and so on. A
ride (RideInfo) is a table of 0x78 pointers into it, one per slot (CAR_PART_ID). The front end
builds rides from presets (FEPresetCars) and from the player's car configs (FECarConfig).
Readers: `tools/carparts.py` (host) and `3DS Files/source/carparts.c` (3DS, reads GLOBALB in
place). TASKS.md #93.

Retail loader: LoaderCarInfo (Speed.elf 0x80184fcc), the 0x80034602 arm. It byte-swaps the pack
on the GameCube, turns the offsets into pointers, links the pack into CarPartDB, and fills the
paint and vinyl group tables the garage screens use. The PC data is little-endian.

## Layout

A container chunk 0x80034602 with four children, in this order in the PC's GlobalB:

| Chunk | Size (PC) | Contents |
|---|---|---|
| 0x34603 | 0x20 | header: +0x10 u32 number of parts (4537), +0x18 u32 number of attributes (8113); the rest is the loader's runtime fields (list links, pointers) |
| 0x34606 | 0x5300 | string table: NUL-terminated names, addressed by byte offset |
| 0x34605 | 0xfd88 | attributes: {u32 hash, u32 value} x n |
| 0x34604 | 0x352b0 | parts: 0x30 bytes each, sorted by car type hash (ascending, unsigned) |

## Part record (0x30 bytes)

| Offset | Type | Field |
|---|---|---|
| 0x00 | u32 | name: offset into the string table (the loader makes it a pointer) |
| 0x04 | u32 | car type: bStringHash of the car type name (`SKYLINE`), or of a shared set (`WHEELS`, `BRAKES`, `EXHAUST`, `PLATES`, `WINDOW_TINTS`, `NEON`); paints, vinyls and decal textures sit under one more hash (0x00009287) |
| 0x08 | u32 | part hash: the key presets and car configs store |
| 0x0c | u32 | paint parts: the paint type hash (the loader counts paints per type and level) |
| 0x10 | s8 | slot (CAR_PART_ID, names below) |
| 0x11 | u8 | upgrade level |
| 0x12 | u8 | vinyl group (ConvertVinylGroupNumberToVinylType) |
| 0x14 | u32 | first applied attribute: index into the attribute table (the loader makes it a pointer) |
| 0x18 | u32 | a second attribute list, same form |
| 0x1c | s16 | number of applied attributes |
| 0x1e | s16 | number in the second list |
| 0x20 | u32 x 4 | the part's model, LOD A..D: the bStringHash of each solid's name (`SKYLINE_KIT00_BODY_A`..`_D`), 0 for none (CarRenderInfo's ctor 0x8016e830; see Models below) |

Attribute values are numbers, or string table offsets for the string attributes
(GetAppliedAttributeString 0x80188628). Known attribute hashes: `RED`, `GREEN`, `BLUE`, `GLOSS`
(paints), `NUMCOLOURS`, `REMAP`, `TEXTURE` (vinyls), 0x10c98090 (a name hash; FindVinyl's key),
0x6ba02c05 (the paint's light material, for example METPAINTGOLD 0xc248eae7).

## Lookups

- **GetCarPart(car, slot, part, after, level)**, 0x80188790 (PC 0x57ce10). `car` 0 means any car
  type. Otherwise ScanHashTableKey32 (0x8015aec0) binary-searches the sorted parts for the first
  one of that car type, and the walk *stops* (returns NULL) at the first part of another car type.
  `slot` -1 is any slot, `part` 0 is any part, and `level` 0xffffffff is any level. `after`
  continues past a part (GetNextCarPart 0x80188aa0). The CarType overload (0x801888c0) takes
  car type 0x23 as "no car type" (hash 0), and anything else as bStringHash(CarTypeInfo +0x20).
- **GetAttribute** 0x80188550: the first attribute in the applied list with that hash (hash 0
  matches the first attribute). GetAppliedAttributeUParam (0x801886b0) gives its value, or the
  default when the part has no such attribute.
- **FindVinyl(h)** 0x800ca3a4 (PC 0x4bc790): walks the slot-0x1f parts of any car type and returns
  the first whose attribute 0x10c98090 equals `h`. A part without the attribute counts as 0.

## BuildRideInfoFromPreset (GC 0x800c0400, PC Speed.exe 0x4b26f0)

It starts with RideInfo::Init (0x80188e54), which clears all 0x78 parts. Then, for each of the
preset's 0x78 {slot, hash} pairs in order, the part comes from:

| Slot | Lookup |
|---|---|
| 0x1e, 0x26..0x39 (paints) | GetCarPart(no car, 0x1e, h); none when h is 0 |
| 0x1f..0x22 (vinyl layers) | FindVinyl(h) |
| 0x3b..0x72 (decal textures) | GetCarPart(no car, 0x3a, h); none when h is 0 |
| 6 WIDE_BODY | GetCarPart(the car, 6, h); none when h is 0 |
| 0x12 LICENSE_PLATE | **PC only:** GetCarPart("PLATES", 0x12, h) (inlined at 0x4b2897). The GameCube has no such case, so it looks under the car's own type and finds nothing: GC preset cars have no plate |
| 0x11 WHEEL | GetCarPart("WHEELS", 0x11, h), else the car's own |
| 0xf, 0x10, 0x73, 0x74 | the car's own, else "EXHAUST", "BRAKES", "WINDOW_TINTS" or "NEON" |
| anything else | GetCarPart(the car, slot, h) |

Then SetPart(slot, part) (0x8018a064), except for slot 0x13 and slots of 0x79 or more. Later
pairs overwrite earlier ones, the {0, 0} padding pairs included. Slot 0 with hash 0 takes the
car's first slot-0 part.

FE_SKYLINE (the main menu's car) resolves to 47 parts, check value 0x00340b69 (the sum over
slots of (slot + 1) * (part index + 1)). Both readers print it: `tools/carparts.py --preset
FE_SKYLINE`, and the 3DS at boot. They matched in Azahar on 2026-11-13.

## FECarConfig::BuildRide (GC 0x800ba15c, PC Speed.exe 0x4ac5a0)

The player's cars (FEPlayerCarDB +0x2038, twenty of 0x348; the count at +0x61d8) and the career
car (FECareerManager +0x0) are FECarConfigs, saved as they are in the PC's .ugd (userprofile.h).
FECarConfig is a PresetCarSlot (0x338 bytes) followed by +0x338 the performance measure (f32),
+0x340, and +0x344 the car's handle. The PresetCarSlot:

| Offset | Type | Field |
|---|---|---|
| 0x08 | u32 | car type: GetCarTypeInfo's key (0x80188aec), CarTypeInfo +0xd0 = bStringHash(name) |
| 0x0c | u8 | copied to RideInfo +0x425 |
| 0x10 | s8[0x78] | each slot's part slot (the part's own +0x10; vinyl layers keep 0x1f) |
| 0x88 | s8[0x78] | each slot's car type, an index into the table below |
| 0x100 | u32[0x78] | each slot's part hash; 0 = no part |
| 0x2e0 | 0x58 bytes | copied to RideInfo +0x08 |

BuildRide is PresetCarSlot::FillRideWith (0x800b989c): RideInfo::Init, then for slot i
SetPart(i, GetCarPart(table[+0x88[i]], +0x10[i], +0x100[i], 0, any level)) when the hash is set,
else SetPart(i, none); then the two copies and RebuildPhysicsInfo. The composite names are
DUMMY_SKIN2 / DUMMY_WHEEL2 for player 1, else DUMMY_SKIN1 / DUMMY_WHEEL1. The PC does the same.

The table is CarPartDatabase's car type hashes: Speed.elf 0x802bb5b0 and Speed.exe 0x6fb730 hold
the same 29 (FOCUS, NEON, CELICA, SUPRA, ECLIPSE, S2000, ?, RSX, IMPREZA, LANCER, INTEGRA, CIVIC,
TIBURON, 350Z, RX7, PEUGOT, GOLF, SENTRA, MIATA, 240SX, SKYLINE, WHEELS, EXHAUST, WINDOW_TINTS,
BRAKES, NEON, PLATES, ?, ?). 0x19 is the neon lights' type, whose name hash is the Dodge Neon's.

Both readers resolve a save's cars: `python tools/carparts.py --save <name>_autosave.ugd`, and
the 3DS at profile load. `tools/carbuild_check.py --save <ugd> --car career` compares the built car.

## UpdatePartsEnabled (RideInfo, 0x8018a0b0)

SetPart (0x8018a064) runs it after every part. It fills the ride's enabled[0x78] (RideInfo
+0x6a4), which CarRenderInfo::Render reads, and with a wide body it also rewrites four parts.
Running it once after the last SetPart leaves the same ride. Readers:
`carparts.update_parts_enabled` and `cp_update_parts_enabled`.

- Everything starts enabled.
- An attribute 0xe80a3b62 on any part names a slot (by the bStringHash of its CarPartIDNames
  name) to turn off. The hoods turn off DECAL_HOOD this way.
- WHEEL (0x11) is off while the preview part (RideInfo +0x71c, the part a customise screen is
  showing) is a BRAKE, or a CALIPER paint.
- HOOD (8): with no hood, or the hood off, ENGINE is on. Otherwise, when the preview is an ENGINE
  part with an upgrade level or a HOSE paint, the hood and DECAL_HOOD go off and ENGINE on (the
  engine shows through an open hood). Otherwise ENGINE is off: the stock engine is under the
  hood. So FE_SKYLINE's ENGINE part is not drawn.
- WIDE_BODY (6): with none, FRONT_BUMPER, REAR_BUMPER, SKIRT and BODY are on, the four narrow
  door and quarter decals (0x16..0x19) on and the wide ones (0x1a..0x1d) off. With one, the
  reverse, and slots 0x1a..0x1d are set to the car's parts whose hash is the bStringHash of
  `<car>_WIDE<group>_DECAL_LEFT_DOOR_RECT_MEDIUM` (and RIGHT_DOOR, LEFT_QUARTER, RIGHT_QUARTER),
  `<group>` being the wide body's vinyl group byte.

## Models (CarRenderInfo's ctor 0x8016e830)

For each part slot 0..0x1d the ctor inits four models from the part's +0x20..+0x2c hashes. A
hash whose solid is not loaded falls back to the last one that was, starting from LOD B's; a
zero hash leaves the model empty. The front end draws LOD A. The solids come from the car's
GEOMETRY.BIN (CARS/<CarTypeInfo +0x20>) and the shared WHEELS, BRAKES, EXHAUST and PLATES ones.

In game, Render (0x80171cdc) picks the LOD itself from the car's size on screen:

- **Size:** `eView::GetPixelSize(view, car pos, 3.0)` (0x80163908).
  - It is 0 when the car is more than 3 m behind the camera's plane.
  - Otherwise it is `(int)(3 * H / (dist - 3))`, or `(int)(2 * H)` when `dist - 3 <= 1.5`.
  - `dist` is the distance from the camera.
  - `H` is eView +0xc, set by CreateViewMatricies (0x800056c4) from `CalculateH(fov)` (0x80005654): `256 / tan(fov / 2)`, independent of the screen's size.
- **Culling:** a car of 3 pixels or fewer is not drawn.
- **Body LOD:** the LOD walks down `CarBodyLodSwapSize` (0x8028366c: 120, 45, 20, 0) while the size is under the current entry, then is capped at 3. So 120 px and up is A, 45–120 B, 20–45 C, and under 20 D.
- **Arguments:** both CARPART_LOD arguments are 0 from RenderCars (0x801759d4).
  - The second argument is the wheels' LOD (models at CarRenderInfo +0x14cc + lod × 0x18). It moves with the body's and is capped at 2.
  - The body's LOD is lowered from 3 to 2 when the CarRenderInfo has a Car (+0), Car +0x3c8 == 0 and CarRenderInfo +0x1d3c != 0 (fields not yet named).
- **Debug overrides:** two r13 statics (-0x6aa0 body, -0x6a9c wheels) override the LODs when they are not -1.
- **Port status:** ported for the race. carbuild_set_lods(4) builds LODs B..D next to A with
  Render's per-LOD parts:
  - the body's slots at the LOD (part_model_lod: the ctor's fallback);
  - mirrors and exhausts at A / B only, the plate at A..C, the exhausts and plate always their
    LOD A models at the LOD A body's markers;
  - the brakes at A / B, their LOD B model in game (GameFlowManager state != 3), LOD A in the
    front end;
  - the wheel at LOD min(lod, 2), none at D.

  The lower LODs' textures that LOD A has are written with blob offset 0xFFFFFFFF and borrowed
  from the LOD A model (model3d_load_mem_shared). carrender_pick_lod does GetPixelSize and the
  swap-size walk each frame (H from the chase camera's FOV); 3 px or fewer is not drawn. The
  front end builds LOD A only. Not yet: the LOD 3 -> 2 rule, the debug overrides, split screen,
  and the in-game hull shadow that fades between swap sizes 45 and 20.

Solid names are cut to 28 characters, so a car's LODs can share a name
(`SKYLINE_KIT00_LEFT_SIDE_MIR` for all four mirror LODs). Look solids up by hash, never by name.

`tools/car_pack.py` and `3DS Files/source/carbuild.c` build a ride's models from these rules (the
replacement tables, the composite skin and wheel, the light materials and Render's placement are
in their header comments). `tools/carbuild_check.py` checks that the two give the same bytes.

## Slots (CarPartIDNames, Speed.elf 0x802c50b8)

0 BASE, 1 FRONT_BUMPER, 2 REAR_BUMPER, 3 LEFT_SIDE_MIRROR, 4 RIGHT_SIDE_MIRROR, 5 BODY,
6 WIDE_BODY, 7 ROOF, 8 HOOD, 9 TRUNK, 10 SKIRT, 11 SPOILER, 12 ENGINE, 13 HEADLIGHT,
14 BRAKELIGHT, 15 EXHAUST, 16 BRAKE, 17 WHEEL, 18 LICENSE_PLATE, 19 DECAL_HOOD,
20 DECAL_FRONT_WINDOW, 21 DECAL_REAR_WINDOW, 22..25 DECAL_LEFT_DOOR, _RIGHT_DOOR, _LEFT_QUARTER,
_RIGHT_QUARTER, 26..29 the WIDEBODY_ versions of those four, 30 BASE_PAINT, 31..34 VINYL_LAYER0..3,
35 VINYL_HOOD, 36 VINYL_SPOILER, 37 PAINT_ENGINE, 38 PAINT_SPOILER, 39 PAINT_BRAKE,
40 PAINT_EXHAUST, 41 PAINT_RIM, 42..57 VINYL_COLOUR0_0..VINYL_COLOUR3_3, 58 DECAL_TEX,
59..114 DECAL_{HOOD, FRONT_WINDOW, REAR_WINDOW, LEFT_DOOR, RIGHT_DOOR, LEFT_QUARTER,
RIGHT_QUARTER}_TEX0..7, 115 WINDOW_TINT, 116 NEON, 117 CV, 118 WHEEL_MANUFACTURER, 119 MISC.
The table has 0x78 entries, and so does RideInfo's part table, so 0x77 (119 MISC) is the last
slot.

## Stock defaults and the performance measure (FECarConfig::SetDefaults)

`3DS Files/source/rideinfo.c`, checked by `tools/src/rideinfo_test.c` against a PC save.

- SetDefaults 0x800b9f50 (PC 0x4acb90) -> RideInfo: Init (no parts, spec zeroed), SetStockParts
  0x80189034 (per slot 0..0x77 except 6, 0xc, 0x1f..0x22: the first part of the car (GetCarPart by
  bStringHash(CarTypeInfo +0x20)) at level 0; slot 0x10 the first BRAKES part at level 0; slot 0x12
  falls back to the first PLATES part; then the decals 0x14..0x19, 0x13 by name
  `<car>_DECAL_{FRONT_WINDOW_WIDE, REAR_WINDOW_WIDE, LEFT_DOOR_RECT, RIGHT_DOOR_RECT,
  LEFT_QUARTER_RECT, RIGHT_QUARTER_RECT, HOOD_RECT}_MEDIUM`, set even when absent),
  SetRandomPaint 0x80189fd0 (the database's first slot-0x1e part; 0x1f..0x22 none), the base
  paint GetCarPart(any car, 0x1e, CarTypeInfo +0xc5c) when found.
- FillWithRide 0x800b9b2c: +0 = 1, +8 bStringHash(name), +0xc = 0xff, +0x10 / +0x88 / +0x100 per
  slot (part slot, car type index, hash; zeros when none), +0x2e0 the spec; SetDefaults adds
  +0x338 the performance, +0x340 = 0.0, +0x344 the handle; +0x04 and +0x33c untouched.
- The performance (RideInfo +0x428): RebuildPhysicsInfo 0x8018a974 builds CarPhysicsInfo
  (BuildCarPhysicsInfo 0x8017d2a8 from CarTypeInfo +0x110, 0x8b0 bytes), adds
  (body + suspension + tyre levels) / 9 of the aero records (CarTypeInfo +0x7d0 + +0x800 ...),
  makes the 64-entry acceleration table over 0..98.346 m/s (MakeAccelerationTable 0x8018d1e8:
  75 samples 3 mph apart, optimal shift points), then sums (accel - v^2 Cd / mass) x 1.34108 while
  accel exceeds drag. Class: PerformanceClassRange {0, 280, 390, 500}.
- Stock figures (PC data, = the PC save's): GOLF 141.49, FOCUS 172.76, MIATA 188.36, NEON 188.54,
  CIVIC 176.59, PEUGOT 187.63, CELICA 234.52, ECLIPSE 217.61, RX7 315.72, SUPRA 215.91, S2000
  277.07, RSX 223.17, IMPREZA 194.27, LANCER 158.60, INTEGRA 233.08, TIBURON 200.00, 350Z 253.07,
  SENTRA 205.36, 240SX 206.50, SKYLINE 340.19.
