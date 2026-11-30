# Retail car damage (CarDamage / BodyDamage)

Traced from the GC build (Speed.elf). Ported in `3DS Files/source/cardamage.c` and wired up in
racescene.c, collworld.c (the impulse hook) and carbuild.c (the box and the item markers).

## When it is on

- The global `DAT_802f571c` (.bss, so off at boot) gates everything. It is set only by
  `ToggleDamage` 0x800cceac (the drag race pause menu's Damage row) and by the replay event.
- While it is off, `AddDamage` adds nothing, and `GetVisibleDamageAmount` and
  `GetVisibleTotalDamage` both read 0. A normal race therefore never shows damage.
- Port: the pause menu's Damage row (On 0x63C, Off 0xCCFA) calls `racescene_set_damage`.
  The test hook is `DebugDamage=1` in the config.

## Adding damage

- `CarCollisionBody::AddDamage` 0x80072828 computes `in = |J| x ImpactDamageIntensityScale`
  (0x803c0ec4 = 0.013) and calls `CarDamage::AddDamage` 0x8019cf50 with the hit in the car's
  frame.
- The hit is ignored when `in < 0.05` (0x80287d34).
- `BodyDamage::GetSectorNumber` 0x8019c910 picks the sector. The hit's x / y across the box gives
  an 8 x 8 cell. The two diagonals then pick one of four 8-sector runs:
  - fx <= fy, and 1 - fy < fx: sector `ix + 24`;
  - fx <= fy otherwise: sector `iy + 16`;
  - fx > fy, and 1 - fy < fx: sector `8 - iy`;
  - fx > fy otherwise: sector `16 - ix`.
- `AddDamageToSector(s, in, in)` runs on the hit sector. Its neighbours ±1..4 (wrapping round 32)
  get the add halved at each step (0x80287d38 = 0.5).
- `AddDamageToSector` 0x8019d0d8:
  1. It works out `cur = byte / 128` and `new = clamp01(cur + add)`. If they are equal it stops.
  2. It calls `SetDamage` 0x8019c838, which stores `byte = new x 128` and keeps the 16-bit total.
  3. It recalculates the breakable items (`RecalculateBreakableDamage` 0x8019d034).
  4. If an item's level changed and the impulse is under 0.2 (0x80287d48), the sector goes back
     to `cur`. Otherwise the new item bits are stored at CarDamage +0xe0.
- `AddDamage` ends with `ApplyDamage`.

## Readings

- `GetVisibleDamageAmount` 0x8019c9ec returns `byte / 128`.
- `GetVisibleTotalDamage` 0x8019ca54 returns `total / 128 / 32`.
- The GC's psq_l loads (GQR2 / GQR3) read the sector bytes and the total as plain u8 / u16.

## The box and the items

- The box is `CarRenderInfo`'s ctor union of the LOD A model boxes in slots 0..11, grown by 0.1.
  An empty model counts as the point 0,0,0. `SetBBox` stores it at BodyDamage +0x4c..+0x58.
- `BreakableCarDamageInfoTable` 0x802c56e4 holds 15 records of 0x24 bytes each:
  - +4: the position marker's name hash;
  - +0xc / +0x10 / +0x14: the damage that levels 1 / 2 / 3 need;
  - +0x18: the envmap flag;
  - +0x1c: the effect id.

| Item | Levels 1 / 2 / 3 | Effect |
| --- | --- | --- |
| Mirrors L / R, plates rear / front | 0.25 / 0.5 / 0.75 | 14..17 |
| Headlights L / R | 0.25 / 0.35 / 0.5 | 18, 19 |
| Brakelights L / R | 0.25 / 0.45 / 0.65 | 20, 21 |
| Windows F / R / LF / LR / RF / RR | 0.25 / 0.5 / 0.75 | 23..28 |
| Radiator | 0.7 / 0.85 / 0.95 | 6 |

- `InitSectorPositions` puts each item in the sector of its marker. It searches the marker in the
  LOD A models of slots 0..29 and uses row 3's x / y (marker +0x40 / +0x44).
- An item with no marker keeps the ctor's 0xff and never breaks.

## ApplyDamage 0x8019d1c8

- It runs only when the per-car visible flag (+8) is set. `SetVisibleDamageEnabled(1)` sets that
  flag, and `CheckForWildCollision` calls it when a drag car is totalled.
- It first calls `BodyDamage::ApplyDamage` 0x8019caa0. When the visible total has changed, that
  runs each deform model's vertex function (BodyDamage +0x5c models from +0x60, 0x1c each) and
  re-packs the sector bytes. The PC car files have no deform models (see below), so it only
  re-packs.
- For each item whose level changed since the last call:
  1. for an item whose table +0x18 is set, `BodyDamage::SetEnvironmentMapping(marker, level == 0)`
     0x8019cbb4, which is an empty function (`blr`) in retail, so nothing changes;
  2. `PlayGlass`, which is an empty function in retail;
  3. `TriggerEffect(effect, BreakableCarDamageIntensities[level])`, where the intensities are
     {0, 0.1, 0.4, 1};
  4. `UpdateCarReplacementTextures`.
- Port: the effect fires through `particles_car_effect`.

## The damaged windows (UpdateCarReplacementTextures 0x801709e4)

- ApplyDamage ends with it, and the ctor runs it once. It covers only the six windows (items
  8..13), never the lights.
- Each window has two replacement entries, from the ctor's WINDOW_ six (CarRenderInfo +0x79c,
  0x10 apart) and WINDOW2_ six (+0x7fc). The window's level (`GetDamageAmount`) picks the new
  texture from `DamagedWindowHashes` 0x802c4278 and `DamagedWindow2Hashes` 0x802c4288:

| Level | WINDOW_ entry | WINDOW2_ entry |
| --- | --- | --- |
| 0 | WINDOW | WINDOW2 |
| 1 | WINDOW_DAMAGE0 | WINDOW2_DAMAGE0 |
| 2 | WINDOW_DAMAGE1 | WINDOW2_DAMAGE1 |
| 3 | WINDOW_DAMAGE2 | WINDOW2_DAMAGE2 |

- A changed entry gets its cached TextureInfo (+8) reset to -1. It then zeroes +0x50c.
- All eight textures are in GlobalB, at 128 x 128.
- Port:
  - carbuild tags each body batch whose solid texture is one of the twelve window names, for
    LOD A and the race's lower LODs (`bodyTags`).
  - model3d keeps tagged batches apart when it merges batches (`model3d_load_mem_tagged`), so
    `model3d_set_tag_texture` can swap one window's texture.
  - `carbuild_window_textures` builds the six damaged textures once per drag race (511 KB).
  - The car files' glass is drawn with the window tint's light material, so the cracks show
    dark.
  - The test hook `DebugDamage=2` starts every racer fully damaged, in any race.

## Smoke

- In 0x80027954, a car whose visible total is over 0.9 smokes `DAM_ENGINE` at 1.
- Otherwise, a radiator at level 3 with a total over 0.65 steams `DAM_RADIATOR` at 1.
- The drag heat's smoke comes before this and is separate (docs/retail_particles.md).

## Not ported yet

- The crash camera when a totalled car's player gets it (RequestZone 6 at 0x8006d940). That path
  calls `SetDamageToFull` 0x8019d300, which adds 1.0 to every sector at impulse 9999.
  `cardamage_full` is ready for it.
- `SetDamageToZero` at ClearZone, `Player::ImpactDamage`, and damage on traffic cars.

## PC car files

The PC car files have no BodyDamage deform chunk (0x34030), so the body never dents.
