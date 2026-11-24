# Front-end formats: textures, FEng, language, fonts (TASKS.md #22, #25, #26)

Checked 2026-11-12: the UG1 PC data against the parsers copied from NFSU2-3DS (`texpack.c`,
`fng.c`, `langbin.c`, `ffn.c`) and against the `Speed.elf` DWARF.

**Verdict: all four parsers read UG1's boot-path data as it is. None needs a format change.**

## Texture packs (TPK), #22

Chunks: `0xB3300000` (pack), `0xB3310000` (info), `0xB3320000` (data). Inside the info chunk:

| Child | What | UG1 |
|---|---|---|
| `0x33310001` | pack header (name, file) | 124 B |
| `0x33310002` | hash table, 8-byte records | as UG2 |
| `0x33310004` | `TextureInfo` records | 0x7C each |
| `0x33310005` | format records | 32 B each, one per `TextureInfo` |
| `0x33320002` | pixels (palettes packed at the head) | as UG2 |

The `TextureInfo` DWARF layout (Speed.elf, `src/ecstasy/eEnvMapE.cpp`, size 0x7C) matches every
field `texpack.c` reads:

- 0x24 `NameHash`
- 0x30 `ImagePlacement`
- 0x38 `ImageSize`
- 0x3C `PaletteSize`
- 0x44/0x46 `Width`/`Height`

Formats over every texture on the boot path (format record +0x14, with `ImageCompressionType`
at +0x4A):

| File | Textures | DXT3 (36) | DXT1 (34) | 0x15 raw BGRA (32) | 0x29 P8 (8) |
|---|---|---|---|---|---|
| `FrontEnd/FrontB.lzc` | 537 | 505 | 32 | | |
| `Global/GlobalB.lzc` | 83 | 25 | 36 | 6 | 16 (palette 0x400) |
| `Global/GLOBALA.BUN` | 4 | 4 | | | |
| `Global/DYNTEX.BIN` | 102 | 90 | 12 | | |
| `Global/HUDTEX.BIN` | 88 | 88 | | | |
| `Languages/LanguageTextures.bin` | 8 | 7 | | 1 | |

All four codes are the ones `texpack.c` decodes, and no texture has an unknown format.

**UG1 compressed textures, chunk `0x33310003`** (found while booting to the menu in Azahar,
2026-11-12). UG2's TPK has nothing like it. In `DYNTEX.BIN` (102 textures), `HUDTEX.BIN` (88)
and `LanguageTextures.bin` (8), the info sub-container (`0xB3310000`) holds an extra table of
20-byte records next to `0x33310004`/`0x33310005`:

| Offset | Field |
|---|---|
| +0x00 | texture name hash (the same as `TextureInfo` +0x24) |
| +0x04 | byte offset of a `JDLZ` 2.10 block, from the start of the file |
| +0x08 | the block's compressed length |
| +0x0C | 0x100 in every record |
| +0x10 | 0 in every record |

- Every texture in those three files is listed, and all 198 blocks decompress to exactly
  `ImageSize` (+0x38): the top level plus every mip.
- `ImagePlacement` (+0x30) then indexes that unpacked layout, not the pixel leaf on disk.
- Every file that has the table puts its container at offset 0, so file-relative and
  container-relative offsets read the same. The port takes them as file offsets. Nothing seen so
  far tells the two apart.
- `FrontB.lzc`, `GlobalB.lzc` and `GLOBALA.BUN` have no such table. Their textures are plain leaf
  slices, as in UG2.
- None of the compressed textures is P8, so no compressed CLUT layout has been seen.
- `texpack.c` (UG1 change): `find_info_tables()` records the table. `build_entries()` emits each
  listed texture with `compLen`/`unpackedLen` and leaves it out of the leaf-length recovery.
  `decode_entry_rgba()` JDLZ-unpacks it before decoding.
- Before this change, the copied loader read the compressed bytes as raw DXT. It kept only 2/8,
  23/102 and 44/88 of those textures and garbled the TT14i text.

`texpack.c`'s 512-entry cap (from UG2) dropped the last 25 of `FrontB.lzc`'s 537 textures. It is
now 1024, and each table is shrunk to its real count after loading.
Resource texture names hash with GetBaseName -> uppercase -> `bStringHash` (`LoadResources`
0x801027e0, `GetBaseName` 0x80102574, `bStringHash` 0x8016c3c4): 17/17 FEng references resolved.
Track and car packs are checked with #23 and #55.

## FEng packages, #25

Chunk `0x30210` = {u32 package-name hash, one JDLZ block}. The block decompresses to an
`FEn\xE7` package (version 0x20000), the same as UG2. `tools/fng_extract.py` pulls all 147
packages from `FrontB.lzc` and `tools/fng_parse.py` parses them.

**Console or `_PC` packages?** FrontB ships both, for example `MU_Main.fng` and
`MU_Main_PC.fng`, or `LS_Splash.fng` and `LS_Splash_PC.fng`. The port follows the GameCube logic:

- `FEngGetMainMenuPackageName__Fv` (Speed.elf 0x8010019c) returns `MU_Main.fng`.
- The `_PC` names occur only as entries in a static screen table (`__static_initialization...`
  0x800dc6e0).
- `IntroFMVScreen::NotificationMessage`, `OptionsSelectorMenu::GoBack` and the other menu code
  all reference the console names.

`MemCardBoot.fng`, `LS_EAlogo.fng`, `LS_Splash.fng` and `MU_Main.fng` are all in FrontB.

**Depth cull.** `FEngine::RenderObject` (Speed.elf 0x800fd980) hands an object to the sorter
only when its depth, after its pivot and position go through its groups' frames, is above 0.0
(constant 0x8027a96c; `cFEng::GetViewTransformation` 0x80102b3c is the identity). Objects at
depth <= 0 never draw. `RenderGroup` (0x800fd7b0) also skips groups whose alpha is 0. Of the
packages the port draws, only `MU_Garage.fng` has such objects (eight at depth 0).
`Loading.fng`, `loading_boot.fng` and `Chyron.fng` come from the global packs, as raw packages
(see "Loading screen" below).

## Language, #26

The PC loads `LANGUAGES\<LANG>.BIN` (`Speed.exe` strings: `LANGUAGES\ENGLISH.BIN`,
`LANGUAGES\LANGUAGETEXTURES.BIN`).

Chunk `0x39000` header: `{wcharTableOffset 0x10, numStrings 0xF06 (3,846), tableOffset 0x1814,
stringsOffset 0x9044}`. That is a 256-entry wchar table, then 8-byte `{hash, offset}` entries
sorted by hash (0x1814 + 3,846 x 8 = 0x9044). This is exactly `langbin.c`'s layout.

Keys hash with `bStringHash` on the label. For example, `MU_MAIN_OPTIONS` resolves to "OPTIONS".

`LANGUAGE_*.bin`, `Labels.bin` and `Largest.bin` are not referenced by `Speed.exe`, so they are
leftovers and are not staged. For instance, `LANGUAGE_ENGLISH.bin` is a bare, older string table
of 3,845 entries. The `agree.*` files are the PC online EULA and are not used.

## Fonts, #26

`English.bin` holds six `FEngFont` chunks (`0x30201`): `font_arial`, `conduitmditc_tt14i`,
`lcd_let48`, `font_conduitmditctt38bi`, `font_arial12` and `font_impact36`.

Each is a name block, then `FNTF` at +0x200. For every font:

- the flags carry 0x40000, so glyphs are 16 bytes;
- the glyph table sits at +0x80, sorted by code and inside the chunk;
- the kern tables are at +0x18 (0 for two fonts).

This is what `ffn.c` expects. `English.bin` holds no TPK. The six glyph pages are in
`Languages/LanguageTextures.bin`, one texture per font, named and hashed after the font:

| Texture | Size |
|---|---|
| `FONT_ARIAL` | 256 |
| `CONDUITMDITC_TT14I` | 256 |
| `LCD_LET48` | 128 |
| `FONT_CONDUITMDITCTT38BI` | 512 |
| `FONT_ARIAL12` | 256 |
| `FONT_IMPACT36` | 512 |

So the boot needs `LANGUAGETEXTURES.BIN` before any FEng text draws.

## Customize car browser (MainMenuCarCustomize), #93

- MU_MainMenuCarCustomize.fng. Messages (NotificationMessage 0x800d5074): left 0x9120409E,
  right 0xB5971BF1, accept 0x0C407210 / 0x406415E3, back 0x911AB364, tick 0xC98356BA.
- The list (BuildSelectableCarList 0x800d4d24): the profile's FECarConfigs (FEPlayerCarDB at
  profile state +0x8: configs at +0x2038, 0x348 each, count +0x61d8; FECarConfig +8 car type
  hash, +0x338 performance, +0x344 handle), sorted ascending by SortCarList 0x800d1044's key:
  usage 2 -> 0x1000000, + CarTypeInfo +0xc58 x 0x10000, + 0x100 per car it outperforms, + 1 if
  its name sorts after. IsCarUnlocked 0x800d0ecc: +0xc58 == 0, or the career event that awards
  the car (FRONTB CareerChunk 0x34A02, 0x14c-byte records on the PC (0x140 GC); reward n at
  +0x38 + 12n, type 2 = car, hash at +0x3c + 12n, count +0x74) is won (career +0x34c + event).
- ThumbnailScroller (ctor 0x801061d4, AddNode 0x80106550, SetDesiredItem 0x80106720,
  SnapToItem 0x801067a4, Update 0x80106838, MoveObjectsTo 0x80106c74): one node per car, the
  texture CARSELECT_MANUFACTURER_<CarTypeInfo +0xc0>. Position runs along a tCubic1D (0.5 s).
  Each node's x = centre + pos + offset, shown within +-200; scale (thumbnail_scale
  0x80106bc8) x/320 + 1 left of centre, 1 - x/320 right of it, out to +-320; resized keeping
  its bottom; alpha = scale^3 x its own (70 when locked). For 3 s after a move the nodes follow
  the spline, then the neighbours fade 2.5 a tick down to 40. The centred logo pulses (+0.03 a
  tick over 0..2, a = min(255, f x alpha x 1.1 + 127.5), size x (a/255 x 0.03 + 0.97)) except
  for car types 0x10-0x13.
- SecondaryCarLogo: SECONDARY_LOGO_<CarTypeInfo name>; SelectCar: BRAND_NAME_<maker>. The PC's
  GetBuildRegion is 0 (Speed.exe 0x4c2b00 reads a never-written word), so no regional variants.
- The car changes 0.3 s (CarSelectIdleBeforeLoadSeconds, 0x803c12f8) after the last move;
  sounds 8 / 9 from TranslateLeftRightIntoSound.

## GarageMain.fng (GarageMainScreen), #93

- Pushed over a screen's own package (FEngPushGarageMainPackage 0x80103c68) by the main menu
  and Customize; drawn over the 3D backdrop. Messages (NotificationMessage 0x800bf05c, PC
  0x4b1dd0): 0x0AD4BBDC / 0x18883F75 hide / show the rendering cars, 0x2401CD38 / 0x6C6603DF
  hide / show "Stats" (0x03B7F8AE), 0x56AA7E46 / 0x645E01DF show / hide SecondaryCarLogo
  (0xF80DBCAE), 0x00B7FC3E / 0x8EFAA777 the hypothetical markers on / off, 0xC98356BA tick.
- Stats bars (StatisticsBar): ACCEL 0xCD20936B (marker 0x19598EF7), TOP_SPEED 0xC34FD0D6
  (0xE3507743), HANDLING 0x0D178B58 (0x595086E4). Width = Init width x rating, left edge kept.
- Reputation (DisplayReputation 0x800be4a0): stars 0x58B092EF + i (texture 0xB98EDABF), their
  strings 0x775ADF8E + i, meter 0x3FC13FBE + k (10, texture 0x0E55B9C1). Lit 0xFFB7BF00, dim
  0xFF0080C0 (ARGB). Under 1 dim at 0.75; 1..2 lit at 0.9; 2 and up lit at 0.75, string dim.
  Meter segment lit while the part star's remainder >= 0.15, 0.1 a segment.
- PlayerName_P1 "%s" (profile name), Style_P1 "%s %d" (language 0x29011436, profile state
  +0x4), cashola 0xD6E229BA / credz 0x029566D7 (major mode 1 only). Not in the PC package:
  CarName_P1, BLUEPRINT_<car>, 0x13C45E.
- The ratings: RideInfo::GetAccelRating 0x8018bd64, GetTopSpeedRating 0x8018bc20,
  GetHandlingRating 0x8018bedc, normalised by CheckPhysicsExtrema 0x8018d488 over GLOBALB's car
  types with usage 0. Reputation: CalculateRideReputationPoints 0x801b5c9c over
  ReputationTable 0x802c78e8 and the UpgradeInfo records (FRONTB CareerChunk 0x80034A00's
  0x34A01: 0x20 bytes each, little-endian u32 type, cost1..3, s32 rep1..4; 25 on the PC).

## MU_Garage.fng (GarageScreen), #70

- Opened by LaunchPartsBrowser 0x801157c0 (PC 0x504990): SetDramaticMode 4, SetEditingCar,
  GarageManager::PushScreen(the package it came from), browser mode DAT_80341308 (PC 0x745e40;
  1 career, 2 Customize). Customize's car: the FECarConfig whose handle (+0x344) is the car DB's
  +0x0 (+0x4 in major mode 8).
- GarageManager keeps a list of packages; PushScreen / PopScreen send
  GetMsgForNumScreensInList: 0x1C2D8258 + depth (0..6) to MU_HorizontalBrowserBack.fng.
- The ctor (0x801158ec, PC 0x504be0): ThumbnailScroller("master_thumb", "thumb"); GarageMain
  and the backing pushed when not; 0x6C6603DF to GarageMain (stats shown), 0xE8E61AAB to the
  backing (customize colours). Categories (id, label language hash, texture, package):
  0 0x80F95BD3 BROWSER_VISUAL MU_GaragePartsChooseVisual.fng; 1 0x02D0E7F1 BROWSER_PERFORMANCE
  MU_GaragePerformanceCategory.fng; mode != 1: 2 0xD730CA44 and 3 0xAC20C713 BROWSER_PRESETS
  MU_GaragePresets.fng (load / save); mode 1: 4 0x55DA25C5 BROWSER_TRADE_IN
  MU_UG_TradeCareerCar.fng. Newly unlocked from FECareerManager's UnlockTeller (career +0x1388:
  flags +4, five words +8..+0x18): visual = (mode 1 and flags & 2) or any word or flags &
  0x1000; performance = mode 1 and flags & 1. The current category is LastChosenPartsCategory
  (r13-0x7208, 0 at boot). GarageCategoryHeading 0xFAC7F994 takes the label.
- Messages (NotificationMessage 0x80115f48, PC 0x505330): left 0x9120409E / right 0xB5971BF1
  (no wrap, sounds 8 / 9), accept 0x0C407210 (MoveForwardPackage), back 0x911AB364
  (UserProfileChangeChecker::IsDifferent -> StartProfileAutoSave with 0x12341110, else done),
  0x12341110 / 0x12342220 done (MoveBackPackage on the next tick), 0xC519BFC0 FENG_BUTTON1
  (mode != 1: GenericDialog.fng text 0x76F0458F, Yes 0xF770 -> 0xAABBCCDD, No 0x61C -> 0,
  back 0, current button 2), 0xAABBCCDD MakeStock (SetDefaults) + SetEditingCar +
  SyncActualToEditing, 0xC519BFC3 help, 0xC98356BA tick.
- CustomizeButton 0x2C7D911E and its label 0xA936C3A2 (PC_CHANGE_TO_STOCK) are hidden in mode 1.
  CustomizeButton's text is the language string FENG_BUTTON1, "$JOY_EVENT_FENG_BUTTON1$". On
  the GameCube that event is the X button: ScannerConfigTable (Speed.elf 0x8029e138, 0x20-byte
  ScannerConfig rows, ButtonTexture at +0x18) gives FENG_SELECT 0x9EDACBD8, FENG_CANCEL
  0x9EDACBD9, FENG_BUTTON1 0x9EDACBEF, FENG_BUTTON0 0x9EDACBF0, FENG_HELP 0x9EDACBF1: one name
  with the last letter A, B, X, Y, Z.
- The PC package has top-level objects at the screen's centre (TopMenu(116), (112), (110),
  (72) on WHITE16X16, and "Help" strings 0x0C39BAFB, 0x0C39BAB9, 0x0C39BA77, 0xA87927BE) with
  only an empty Init script. They sit at depth 0, so the render cull (see FEng packages)
  never draws them; the PC shows nothing there.

## MU_HorizontalBrowserBack.fng (HorizontalBrowserBackScreen), #70

- Pushed by GarageScreen when not up; popped by GameMainMenuScreen's ctor (0x800c0b10). The
  ctor (0x801076e8) hides UpgradeLevelIcon 0x12DFBC68 and Crumb_01..06 (no Crumb objects in the
  PC package) and keeps the icon's colour.
- Messages (0x801077c8): 0x1C2D8258..5E SetupBreadCrumbs; level icons 0x50FE8C15 (0, hidden),
  0x2CBD3C8D / 6B / 6C / 6D / 8F (1..5: UPGRADE_LEVEL_STOCK, _1, _2, _3, _UNIQUE; language 2
  STOCK_F, 4 UNIQUE_E); 0xE8E61AAB HeaderBox_1 / _2 to 0x9600FF00, 0xA1F0E37D to 0x6478ADC7;
  0x50FE5DB4 dims the icon (its colour word >> 1), the tick restores it 0.5 s later;
  0xA310E4C9 / 0xF7FBF050 hide / show the package.
- Unlocked_Icon 0xF9095D3C: GarageManager::SetNewlyUnlocked. Select_arrow_left 0x543398D3 /
  right 0xDB157AC6: ThumbnailScroller::UpdateArrowVisibility 0x8010663c (both hidden under two
  nodes, right at the last, left at the first), on every SnapToItem and SetDesiredItem.

## MU_GaragePartsChooseVisual.fng (GarageChooseVisualCategoryScreen), #70

- Ctor 0x8011641c. Categories (language hash, package): Body 0x1371ad
  MU_GaragePartsCategoryVisual.fng; Rims 0x1c1f5a MU_GarageRimsBrandBrowser.fng; Accessories
  0xa12c3d13 MU_GarageAccessoriesCategory.fng; Paint 0x377653b MU_GaragePaintMod.fng; Decals
  0x56ab04cb MU_GarageDecals_Zone.fng; Vinyl 0x3e871f1 MU_GarageVinylLayerV2.fng. Each icon is
  the texture "VISUAL_PART_*". In mode 2 Vinyl is skipped while AreAnyVinylsUnlocked(0) is false.
- Header 0x4ab1e821 takes the current category's name; LockedIcon 0xa8a3681a. A locked category
  plays trigger 7; the forward triggers are 0x33, 0x34, 0x35, 0x36, 0x3d, 0x3e (EAXFrontEnd).
- Back: PopScreen, then MU_Garage.fng. LastChosenVisualPartsCategory r13-0x720c,
  LastChosenVisualCategory r13-0x7210. FilterSoundForBrowser 0x801060d8 drops only
  MENU_LEFT / RIGHT / UP / DOWN.

## Style rewards and purchased parts, #70

- GLOBALB chunk 0x34a08 (LoaderStyleRewardChunk 0x801b50e8): records start at
  (chunk + 0x17) & ~0xf, size >> 5 of them, 0x20 bytes each: +0x00 cost, +0x04 s16 type, +0x08
  hash, +0x0c name (type 1, 16 chars), +0x1c a second hash. The PC file has 114: 32 of type 0
  (vinyl groups, the hash of "<GROUP><level>", e.g. "TEAR1"), 72 of type 2, 10 of type 3.
- Unlocked: the profile's byte at GC +0x290 + index == 1 (UserProfile::IsStyleRewardUnlocked
  0x800b77d8). A key no reward has reads unlocked only for types above 2.
- FECareerPurchasedParts sits at career +0x44c with its vtable first on the PC, so its 0x19 lists
  of 0x24 u32 start at +0x450. MapCarPartIDToCareerUpgrade 0x801b592c gives the list per
  CAR_PART_ID (VINYL 0x1f -> 7).

## MU_GaragePartsCategoryVisual.fng (GarageCategoryVisual), #70

- Ctor 0x80116ee8. Pickables (ePickablePartCategory, language hash): 0 front bumper 0x3ea45dd2,
  1 rear bumper 0x0f456f53, 2 skirt 0x661de4f0, 3 spoiler 0xc93b73fd, 4 hood 0x0016bd49, 8 roof
  scoop 0x90c81258, 0xc wide body 0x0b4e4315; all open MU_GaragePartsBrowser.fng. Customize (mode
  2) shows 0..4 always, 8 when the profile's GC +0xef64 word is set or a roof scoop is owned, 0xc
  when a wide body is owned.
- PartsCategoryHeading 0xc9098dd7 takes the name; LockedIcon 0xa8a3681a. Accept on a pickable with
  no parts does nothing; with a VAPOR / MANTIS wide body on, 0..2 are greyed (thumbnail +0x18)
  and sound trigger 7.
- MapTable (0x80341318, 0x1c per row): +0 category, +4 icon texture hash (VISUAL_PART_FRONT_BUMPER,
  _REAR_BUMPER, ... _ROOF_SCOOP), +8 part name pattern (_KIT%02d_FRONT_BUMPER, ... WINDOW_TINT_STYLE%02d,
  _KIT%02d_WIDE_BODY), +0x10 CAR_PART_ID (1, 2, 0xa, 0xb, 8, 0xd, 0xe, 0x11, 7, 0x73, 0x74, 0xf, 6),
  +0x18 a second car type counted too (tint 0x7c1a7208, neon 0x0019dd0f, exhaust 0xa5b28001).

## MU_GaragePartsBrowser.fng (GaragePartsBrowser), #70

- Ctor 0x80118118. Objects: master_thumb 0x083917ca and 31 "thumb" images (the strip),
  PartsHeading 0x42db8d39, PartsPriceGroup 0x7c5a7469 with PartsPrice 0x082d80bc, LockedIcon
  0xa8a3681a, ModeTitle 0xd2def8c3 (MU_PARTS_BROWSER). The ctor also sets image 0x65af3061 to the
  list's icon; the PC package has no such object.
- Title per list (+0x38): 0 0xa913299a, 1 0xada5e21b, 2 0xc83af60b, 3 0x6301c2c5, 4 0x087a4111,
  5 0xe0283464, 6 0x0895cafc, 8 0x48014c20, 9 0xb96901dd, 10 0x087d60d7, 11 0xba209b97, 12
  0x78b16b24.
- Heading format "%s%s" (0x8027c67c): the part's name, or 0x03b83203 for a level-0 part, then
  " (%s)" (0x8027c674) with 0xed56be1f when it is the installed one; price "%d" (0x8027c684).
- Dialogs (GenericDialog.fng {text, label1, msg1, label2}): install 0x76d94941 / stock body
  0x9c1501e2 / hood decals 0x169b8024 / wide body over decals 0xf22e72bf {0x639, 0xf0aadebb,
  0x541389e5}; buy 0x39223856 {0x639, 0x2f6484d0, 0x541389e5}; hood vinyls 0x784216c7 {0xf770,
  0x8084effa, 0x61c}. Already installed: GenericOKDialog.fng {0x368294c0, 0x639}.

- Lists 9 (tint, slot 0x73) and 10 (neon, slot 0x74): every part from the second car type
  (0x7c1a7208 / 0x0019dd0f); heading the language hash from Tint2Language 0x8034155c (0x13
  pairs) / Neon2Language 0x803415f4 (0x19 pairs), {bStringHash(part name), language}, e.g.
  NEON_RED 0x05054a89, WINDSHIELD_TINT_L1_BLACK 0x89946400; 0x03b83203 when not listed.

## MU_GarageAccessoriesCategory.fng (GarageChooseAccessoryCategoryScreen), #70

- Ctor 0x801240a0. Objects: master_thumb 0x083917ca and "thumb" images, AccessoryCategoryHeading
  0x65fe7279, LockedIcon 0xa8a3681a.
- Categories {id, language, texture, parts list}: 0 neon {0x0019dd0f, 0x02929058, 10}, 1
  headlights {0x0483bc5b, 0xf69ac384, 5}, 2 brake lights {0x3aa425f3, 0x2cbb2d1c, 6}, 3 muffler
  tip {0xa6343aec, VISUAL_PART_MUFFLERTIP, 0xb}, 4 tint {0x1b088f15, 0x3f23165c, 9}. Accept
  pushes MU_GaragePartsBrowser.fng on that list.

## MU_GaragePaintMod.fng (GaragePaintModScreen), #70

- Ctor 0x8011d410. Objects: master_thumb 0x083917ca and "thumb" images, the heading 0x79798547.
- Categories {id, slot checked on accept}: 0 base, 4 rims (0x11), 2 spoiler (0xb), 8 engine
  (physics level), 0xb calipers (physics level), 5 muffler (0xf). Accept: ChosenPaintCategory
  r13-0x71dc, then the colour picker (PC: PC_ColorPicker.fng, Speed.exe 0x50c203..0x50c353).

## PC_ColorPicker.fng (ColorPicker), #70

- The PC's version of the GC ColorPicker.fng. Objects: COLORELEMENT_1..60 (6 rows x 10), Cursor,
  CurrentColor, Level2Locks / Level3Locks, the material name with its arrows, PartsPrice "%d".
- Modes {mode, slot}: base {0, 0x1e}, rims {1, 0x29}, engine {2, 0x25}, spoiler {3, 0x26},
  calipers {4, 0x27}, muffler {5, 0x28}. Materials per mode from
  GetAvailableMaterialsForPaintMode 0x800e77fc; colours: every car type 0x23 part in the slot
  with that brand (Enum2BrandHashMap 0x8033f668) and level.
- Messages: up 0x72619778, down 0x911C0A4B, left 0x9120409E, right 0xB5971BF1, accept
  0x406415E3, back 0x911AB364, materials 0xC519BFC1 / 0xC519BFC2 (L / R), install 0x565AE191,
  buy 0x1C4C008A.

## MU_GarageDecals_Zone / _Size / _Slot / _Brand.fng (the decal screens), #70

- All four: master_thumb / thumb strip, GarageDecalsHeading 0xC7982C82, ModeTitle 0xD2DEF4E5;
  the zone screen's LockedIcon 0xA8A3681A; the brand screen's DecalColorText 0x5B32EE7C
  (0xA39F11F8 / 0x3CC939B4) and its X glyph 0xAAB7EE36. MU_GarageDecals_Brand.fng has 104 thumbs.
- Zone textures DECAL_ZONE_WINDSHIELD / REARWINDOW / LEFTDOOR / RIGHTDOOR / LEFTPANEL /
  RIGHTPANEL / HOOD; layouts DECAL_{L,R}REAR_QP_LAYOUT1/2, DECAL_HOOD_LAYOUT1/2; slots
  DECAL_{LEFT,RIGHT}DOOR_SLOT1..6 (_WIDEBODY), DECAL_{L,R}REAR_QP_L1_SLOT1 / L2_SLOT1..2,
  DECAL_HOOD_L1_SLOT1..4 / L2_SLOT1..8; brands DECAL_ICON_<BRAND> (manufacturers
  CARSELECT_MANUFACTURER_<X>), the remove GENERIC_REMOVE.
- Dialog messages: stock hood 0x780885F9, clear layout 0x928374AB, install 0x5583D1CE, remove
  0x7A45B5C5; X is GS_MSG_BUTTON1 0xC519BFC0.
- FRONTB chunk 0x30240 (WideDecals): u32 count (20), then 0x1c-byte records {+8 car type name
  hash, +0xc / +0xd door slots wide body 1 / 2, +0xe / +0xf quarter slots, +0x10..+0x15 /
  +0x16..+0x1b door slot icon (1-based)}; little-endian.

## MU_GarageRimsBrandBrowser.fng (GarageRimsBrandBrowser), #70

- Ctor 0x8011de1c. Objects: master_thumb 0x083917ca and 16 "thumb" images, BrandHeading
  0x993ab8d6, ModeTitle 0xd2def8c3 (RIM_BRAND_TITLE).
- Pickables: the parts of car type WHEEL_MANUFACTURERS, one per brand; textures
  "VISUAL_RIMS_BRAND_" + name (NFSU for AUTOSTRADA, PIAA, SPARCO, STARK, VEILSIDE, VERSUS);
  heading language hash bStringHash("_BRAND_NAME", part hash), i.e. "<name>_BRAND_NAME".

## MU_GarageRimsStyleBrowser.fng (GarageRimsStyleBrowser), #70

- Ctor 0x8011e7dc. Objects: master_thumb 0x083917ca and 20 "thumb" images, StyleHeading
  0x4863e4c0, PartsPriceGroup 0x7c5a7469 (PartsPrice 0x082d80bc), RimsSizeIcon 0xc53843de,
  LockedIcon 0xa8a3681a, ModeTitle 0xd2def8c3 (RIMS_STYLE_TITLE).
- Pickables: WHEELS parts of the chosen brand in the installed size and the car's fit, one per
  style attr 0x10C98090, which is also the thumbnail texture. Heading "%s%s": the name (or the
  language string <style>_NAME) and " (Installed)". Level icon textures 0x2CBD3C8D, 0x2CBD3C6B,
  0x2CBD3C6C, 0x2CBD3C6D, 0x2CBD3C8F for levels 0..4.

## MU_GarageRimsBrowser.fng (GarageRimsBrowser), #70

- Ctor 0x8011fb28. Objects: master_thumb 0x083917ca and 20 "thumb" images, RimHeading
  0x5962d557, PartsPriceGroup 0x7c5a7469 (PartsPrice 0x082d80bc, "%d"), RimsSizeIcon 0xc53843de
  (textures RIM_SIZE_15 .. RIM_SIZE_21), ModeTitle 0xd2def8c3 (RIMS_SIZE_TITLE).
- Pickables: the WHEELS parts of the chosen style and brand, each thumbnail the style hash.

## Quick Race (QRModeSelect / QRCarSelect / QRTrackSelect / MU_QuickRaceOptions_PC), #67

- Flow: MU_Main's Quick Race (button 0xDE511657) -> MU_QuickRaceModeSelect.fng (QRModeSelectScreen,
  ctor 0x800c5288) -> MU_QuickRaceCarSelect.fng (QRCarSelectScreen 0x800c9db0; X opens MU_Garage.fng,
  A the transmission GenericDialog.fng, ChooseTransmission 0x800cad34; drag skips it) ->
  MU_QuickRaceTrackSelect.fng (QRTrackSelectScreen 0x800c8104, MultiTrackSelect_Group hidden: the
  invisible MultiTrackSelector path) -> the PC's MU_QuickRaceOptions_PC.fng pushed over it
  (Speed.exe NotificationMessage 0x4b8050, Setup 0x4b8750) -> RaceStarter::StartRace 0x800c4604.
- Mode select: Mode_1 0x6c5f0734 .. Mode_7 (String buttons, top down), Description 0x446044e3.
  A mode with no track for its race type (GetNumTracksAvailableForRaceType 0x800b84a8) is greyed
  0xff606060 and accept refuses it.
- Transmission dialog: DialogConfig {0x30003D27 title, 0x61CB0720, button 1 0x1A2826E1 Auto,
  button 2 0x1B3A2485 Manual, 0x5F5E3886, back 0xFFFFFFFF, current}.
- Track select: TRACK_IMAGE_%d / TRACK_%d_ICON / TRACK_NAME_%d, REVERSE_ forms for reverse,
  GENERICPLACEHOLDER when missing. Drift vs. not is TrackInfo flags & 8, sprint display flags & 4.
  DimReverseIcon 0x800c9074 halves the colour, UpdateDimmer 0x800c90e4 toggles it every 0.5 s.
  The best line: FindHighScore 0x800b6bb0 over UserProfile's 0x140 records of 8 bytes {s16 track,
  +2 laps, +3 direction}; units UserProfile +0x50 (0 miles, /1600, language 0x3458a59).
- Options package: rows Option1..9 {Text button, Data, TextString, _Arrow_L, _arrow_r,
  _Arrow_L_Button, _Arrow_R_Button}, the accept button 0x5B9D88B9 (sends 0x0C407210). Rows per
  race type: circuit laps / catch-up / traffic / AI; sprint and lap KO catch-up / traffic / AI;
  free run traffic; tournament laps / races / catch-up / traffic / AI; drag traffic / AI; drift
  laps / AI. Labels: laps 0x7675125B, races 0x379D6C40, catch-up 0xF002B50B (on 0x063C / off 0xCCFA), traffic
  0x896EEC62, AI skill 0x86FBAACC. Back sends PC_Menubar 0x1122aabb, then pops.
- FEng object flag 0x1 is the engine's invisible bit: the PC options package authors it on its
  Data, TextString and arrow objects (the port's load_screen ignores it; qr_apply_invisible_flags
  honours it for the quick race packages only).
- cRaceOptions words (per race type, cFrontendDatabase::GetOptions): [0] cars (player + AI),
  [2] track (-1 none), [3] direction, [4] laps, [5] AI skill 0..2, [6] traffic 0..3, [9] mode
  listed, [10] catch-up, [0xb] races / drag length / free run. The PC keeps them in its config file,
  not the .ugd.
- TheRaceParameters (GC 0x802f56d8, what Setup* fill): +0x00 track, +0x04 direction (0 forward,
  1 reverse), +0x08 traffic, +0x0c float 0.5 (a constant, not the direction), +0x18, +0x24 start
  position, +0x28 laps, +0x2c players, +0x30 AI, +0x40 / +0x41 kind bytes, +0x44, +0x48 free run,
  +0x54 drag length, +0x11c AI skill, +0x120 catch-up. The port's QrRaceEvent (quickrace.h) mirrors it.

## TrackInfo (GLOBALB chunk 0x34201), #67

- LoaderTrackInfo 0x8003e034: an array of 0xfc-byte records, count = size / 0xfc (PC: 31).
  Little-endian on PC. GetTrackInfo 0x8003dfc0 (linear search on +0x6c), GetNthTrackInfo 0x8003e000.
- Record: +0x00 char[0x40] display name ("DT1 - Olympic Square"); +0x40 char[0x29] region = the
  world stream the race loads; +0x69 s8 point-to-point (1 on sprints and drags: Race::FigureOutBoundaries gives them a finish line); +0x6c s16 track number (+0x6e again);
  +0x70 hash; +0x74 race-type flags (1 circuit, 2 drag, 4 sprint, 8 drift, 0x10 free run,
  0x20 tournament, 0x40 lap KO); +0x78 length in metres; +0x7c / +0x80 float record ms forward /
  reverse; +0x84 / +0x88 drift record score; +0xa0 sort group. The rest are unused by the front end.
- Streams in the PC data: L1RA 1001-1008, 1102-1109; L1RB 1201, 1206, 1210, 1214, 1301-1304;
  L1RC 1202, 1305-1308; L1RE 1207; L1RX 1099 (Test Track).

## Options (MU_OptionsSelector_PC / MU_Options_PC), #52

2026-11-14: the selector and the Audio, Camera, Car and Display pages are ported (main.c
run_options_selector / run_options_page); the other categories log "not yet". 2026-11-15: the
options are saved and read back as the PC's "<name>.opt" (below), and the Controller, Saving
Options and Game Trailers pages are ported (below), and then the EA Trax jukebox and Credits
(below).

**The options file, `<name>.opt`.** Speed.exe 0x41c7a0 writes the global
"<CSIDL_COMMON_APPDATA>\NFS Underground\<name>.cfg" (path 0x41c420) as "NAME: value" lines from
the table at 0x700ec0 (BPP, RES, ENVMAP .. SOUNDENABLE: graphics) and then the controller maps,
and then calls 0x41e200, which writes `<name>.opt` beside it; the cfg read 0x41c680 calls the
.opt read 0x41e330. Little-endian:

| Offset | Size | Field |
|---|---|---|
| 0x000 | 4 | version 0x13 |
| 0x004 | 0x2e5 | the options image (0x4aaad0 fills it; 0x4aac70 copies it back) |
| 0x2e9 | 4 | Adler-32 of the image (0x41dd10, as the .ugd) |

The read checks the version, the size and the checksum, and copies nothing unless all three
match. The image, from the PC UserProfile (0x7588c4):

| Image | PC UserProfile | Holds |
|---|---|---|
| 0x000 | (u32 0) | |
| 0x004 | +0x00..+0x0c | the name |
| 0x011 | +0x10..+0xbb | leader board byte +0x11, track map +0x28, units +0x2c (0 MPH), cAudioSettings +0x38 (9 floats), POVs +0x74, drive camera index +0x84, jump byte +0x8d, transmission +0x90, drag transmission +0x98, stability +0xa0, +0xa8, force feedback byte +0xac; EA Trax: jukebox skin +0x64, track mode +0x68, the songs still to play this round +0x6c (front end) / +0x70 (race) |
| 0x0bd | +0x294..+0x363 | the EA Trax table: 26 x {u32 song, u8 playability, 3 pad} |
| 0x18d | +0xbc..+0x20f | the seven cRaceOptions: circuit +0xbc, sprint +0xdc, lap KO +0xfc, free run +0x11c, tournament +0x140, drag +0x1c4, drift +0x1f0 |
| 0x2e1 | +0xeeec | autosave |

The PC writes it on a profile switch (the old profile first, 0x41cf40 / 0x41d030), the
GarageScreen autosave (0x4c96f0), the post-race autosave (0x4c41e6) and at exit (0x41c3d0),
never on leaving Options. The port writes it at the same points (the post-race autosave: on Quit,
with the profile autosave, as StartProfileAutoSave(0x12347770, 2)) and, because a 3DS can be
switched off without the exit, also on leaving Options (PORT). It keeps the file in the save
folder beside the .ugd (PORT), where deleting a profile already removes it. The .cfg has no 3DS
counterpart and is not written. Checked in Azahar (2026-11-15): 749 bytes, version and checksum
right, every changed option stored.
- The defaults are the UserProfile ctor's (0x800b72e8): cAudioSettings +0x5c nine floats 0.9;
  drive camera POVs +0x98 {0, 1, 2, 4}, player 1's index +0xa8 = 1 (Close), player 2's +0xac;
  Jump Cameras byte +0xb4 = 0x80; transmission +0xb8 = 0 (automatic); stability +0xc8 = 0 (on).
  PC: audio 0x7588fc.., POVs 0x758938, index 0x758948, jump byte 0x758951, transmission
  0x758954, stability 0x758964. RaceStarter::SetOptionsMenuSettings 0x800c2964 (the PC's
  0x4b47a0) hands them to cPlayerSettings (+2 stability, +3 transmission, +4 POVs[index]; the PC
  resets an index of 3 to 0 first).
- Audio page (SetupAudio 0x800e2b9c; PC 0x4d1f00..0x4d26f9), title AUDIO 0x0CC8D672: 1 Volume
  0xD677FCF8, 2 Speech and Movie 0x13B655C5, 3 Music 0x1283F74E, 4 Sound Effects 0x3D5027D5,
  5 Car 0xF4795683, 6 Tire 0x9A03C0A1 (the GC adds Audio Mode 0x76A191B3). Each row shows
  option_buttonL/R_nn and minus_nn / plus_nn, no OptionData, and its cVolSlider Toggle(1); the PC
  hides minus_10 / plus_10 / option_button*_10. Draws 0x4cf570, 0x4cf5e0, 0x4cf650, 0x4cf6c0,
  0x4cf730, 0x4cf7a0 (GC DrawMasterVol 0x800e018c..); scrolls 0x4cf810.. (GC 0x800e0574..):
  SetCurValue(cur -/+ step), the setting stored, EAXSound::UpdateVolumes 0x801317d0, the draw, a
  sound only when the value changed. The port feeds audio.c's buses (PORT).
- cVolSlider (Slider.cpp): Init 0x801b3028 with the PC ctor's params (0x4ceda0..): base
  VolSliderBase_n, bars VolSlider_n_1..10, no string, 10 bars, min 0, max 1, step 0.1; nine at
  OptionsMenu +0x15c, 0x3c apart. Draw 0x801b33f4 shows the first (int)(cur / max x 10.05) bars;
  Toggle 0x801b37f0 base, string and bars; SetCurValue 0x801b37c4 clamps to max, then min. The
  PC never uses the VolSlider_Group_n groups.
- Camera page (SetupCamera 0x800e2e68; PC 0x4d270c..), title CAMERA 0xA928EAE9: 1 Favorite Drive
  Camera 0xCADB45D2 (value and arrows; Far 0xA618, Close 0x029248F5, Bumper Cam 0xF7A348FA for
  POVs 0 / 1 / 2; draw 0x800e0c64 / 0x4cfd00, scroll ScrollDriveCamera1 0x800e0e00 / 0x4cfe10:
  the index left wraps 0 -> 2, right 2 -> 0), 2 Jump Cameras 0xEE3EA0D4 (buttons, no arrows, the
  cSlider; draw 0x800e0d8c / 0x4cfdb0, scroll 0x800e0ee8 / 0x4cfec0: SetCurValue(cur -/+ step),
  the byte takes (int)cur).
- cSlider (Slider.cpp): Init 0x801b2f2c; the Jump Cameras one (OptionsMenu +0x8c, the PC's +0x6c)
  is SliderBase_1 / Slider_1, string "blah" (absent), min 0, max 255, step 64, margin 10. Update
  0x801b2e90 steps and clamps; Draw 0x801b32fc puts the handle's top-left at x = (base width - 2
  margins) x (cur - min) / (max - min) - handle width / 2 + base left + margin, y centred on the
  base; Toggle 0x801b3760 base, handle, string.
- Car page (SetupCar 0x800e2f80; PC ~0x4d2823), title CAR 0x6CDA5C36: 1 Transmission 0x30003D27
  (Auto 0x61CB0720, Manual 0x1B3A2485; draw 0x800e0fe0 / 0x4cff80, ToggleTransmission 0x800e11c8
  / 0x4d00e0: 0 <-> 1), 2 Stability Control 0x15AA8262 (On 0xE7286E8D, Off 0x9B3A5569; draw
  0x800e10d4 / 0x4d0030, ToggleHandling 0x800e1284 / 0x4d0180: !value). Both value and arrows.
- Controller page (PC 0x4d2f60), title 0x66E81A04: 1 0xB1EE5266, name only (OptionName_1 and
  OptionNametext_1); its select 0x4d0350 sets 0x735e2c from the device bits 0x735e28, 0x777cc4 =
  the row, 0x72cd08 = 0 and 0x736344 = 0, then switches to PC_Keyboard_Config.fng (string
  0x6c2bf8). That is key remapping, with no 3DS counterpart: the port logs it (PORT).
  2 Force Feedback 0xC4DE788B (SetupSingleButton / Arrow 0x4d1600 / 0x4d16d0): draw 0x4d0210 shows
  On 0x63C or Off 0xCCFA from the byte 0x758970 (PC UserProfile +0xac, GC +0xd0, which the ctor
  sets to 1; saved in the .opt). Scroll 0x4d02c0 flips it on left / right only when the page's
  +0x68 is set (a force-feedback device in the words 0x71d89c..0x71d8a4). Without one the page
  gives OptionName_2 the flag 0x4000000, which the cursor (0x4fa140) and the mouse test
  (0x4eff20) skip, and colours its text, value and arrows 0xFF606060. The pause menu (0x4bf0d0)
  and RaceStarter (0x4b47b3) also read the byte. The port has no rumble device, so the row is
  always greyed and skipped (PORT); the byte is kept for the .opt.
- Saving Options page (PC 0x4d3b60), title 0x767E408E: 1 0xA8F5EF7A (draw 0x4d0900) and
  2 0xC73CA184 (draw 0x4d0940), each OptionName, OptionNametext and SelectButton. Select 0x4d0a10
  / 0x4d0a60 sets 0x777b50 = 1 (save) / 0 (load) and switches to PC_LoadSave.fng
  (PCLoadSaveScreen, ctor 0x416d10: title 0x40E8A107 save / 0xAA3F09D8 load, 8 slots). The port
  shows the rows and PC_LoadSave.fng (main.c run_loadsave; slot files "<name><slot>.ugd", 0..7,
  the same layout as the autosave with the label typed in at +4).
- Game Trailers page (PC 0x4d3f30), title 0x4853C106: 1 row, draw 0x4d0ab0: 0x817D507C when
  0x734998 is 0, else 0x34C9CC95 (0x734998 is never stored to directly; the port shows the first).
  Select 0x4d0b20 sets 0x735e24 = 0 and switches to TrailerMovie.fng. TrailerScreen (GC ctor
  0x800e4e38, PC 0x4d6010) names the "Video" movie by 0x735e24 ("NASCAR" for 0, MOVIES/NASCAR.mad,
  512x256, 1190 frames, letterbox rows 0-30 and the last 24); NotificationMessage 0x800e4fa4
  switches back to the Options page on 0x911AB364 (back) or 0xC3960EB9. The port plays it with
  run_movie_screen and reopens the page; A / START also end it (PORT, as the boot movies).
- EA Trax (EATraxScreen; GC ctor 0x800e4148, SetupList 0x800e4854, NotificationMessage
  0x800e4228; PC vtable 0x6c3e2c, ctor 0x4d4b10). The package is one of four by the profile's
  skin +0x64 (PC table 0x6fb6e8: EA_Trax_Jukebox.fng, _Alpine, _Kenwood, _Audiobahn; nothing but
  the .opt sets it). Objects: per slot n 1..4 TrackNumber_DATA_0n, ArtistName_DATA_0n,
  TrackTitle_DATA_0n, AlbumTitle_DATA_0n, ToggleOnOff_0n and trax_backing_0n; TrackMode_Type
  (SEQUENTIAL 0x0197392B / RANDOM 0x1A4E8AD1), UP_ / DOWN_scrolling_arrow. A Scrollerina (GC
  0x80107018..) shows 26 datums (one per table entry: "0%d" / "%d" number, artist, title, album
  from Songs 0x802c1efc = PC 0x6f4d08, playability Off 0x9CCE9F86 / Menu 0x36A174A0 / Race
  0x36A42006 / All 0x9CCE64C4) through 4 slots. INIT 0x35F8620B lights the slot and plays the
  selected song; up / down scroll (grabbed: move the song, renumber, "Grabbed" on a new slot)
  and play the selected song unless it is off; left / right step the table entry's playability
  (Off, Menu, Race, All, wrapping) and InitEATraxMasks(force); the triggers 0x5073EF13 /
  0xD9FEEC59 step the track mode (0..1) - both builds only test the stream manager's copy of it
  against 99, so RANDOM changes nothing that plays; FENG_BUTTON1 0xC519BFC0 grabs ("Grab") or
  releases ("Release": the datum order becomes the table, InitEATraxMasks(force)); back
  0x911AB364 to the selector. A song plays by PlayFEMusic(song) (mode 99: stream song + 1 only
  if its bit is in either "still to play" mask; no bit taken; the playlist index becomes
  song + 1). The dtor: InitEATraxMasks(force), stop, PlayFEMusic(-2) (the playlist again). The
  port: main.c run_eatrax, femusic.c; FENG_BUTTON1 is X, the triggers L / R; no PC mouse.
- Credits (Credits.fng, Speed.exe 0x6c23a0; GC CreditsScreen ctor 0x800e6de4, CreditsScroller
  ctor 0x800e69b4, BuildCredits 0x800e6abc, Tock 0x800e6c78, GetMaxY 0x800e6bf0, CreditsLine
  HandleSpecial 0x800e66b4 / SetLanguageID 0x800e6854). The package has 20 "NameLine" Strings
  (ConduitMdITC_TT21i, Sj 1, size 0.73), Credits_Ttitle (MU_CREDITS_TITLE) and the BACK help.
  BuildCredits makes each NameLine (package order) a line and keeps every
  bStringHash("CREDITS_LINE_%05d"), i 0..4999, the language has (English.bin: 810 of them, the
  numbers 1..821 with gaps). The lines take the labels in turn, the first at y 240, each the
  previous one's height lower (FEngGetSize of a String: size y x FEngFont::GetTextHeight
  0x801023b4, a line height per line plus the leading per break). A label starting
  "$HEADERBIG$" / "$HEADERSMALL$" prints the rest at size 1.15 / 0.95 in 0xA0CFE9F2; any other is
  a name at 0.73 in 0xC8549AB4. Each tick (0xC98356BA) Tock moves the lines up 30 units a
  second by the real frame time (PrepareRealTimestep 0x801927f0 -> r13 -0x550c); a line whose
  top is above -250 takes the next label below the lowest line (GetMaxY, at least -250), the
  labels wrapping. Up / down (0x72619778 / 0x911C0A4B) Tock one second; back 0x911AB364 to the
  selector. The port: main.c run_credits.
- 0x4f0800 (used by the selects above) switches to the package whose name Ghidra drops (it is in
  EDI). The PC selector's ctor 0x4d43fc keeps a copy of the profile's 0xf660-byte state in
  0x735e38 to see what changed; the port has no counterpart yet.
- GC flow: MU_Main's Options (0x95AD096B) sets major mode 0x10 and switches to the selector
  (GameMainMenuScreen::NotificationMessage 0x800c1198). OptionsSelectorMenu: ctor 0x800e3850
  (SetPreviousButton 0x800e3e60: the last category's button is current), GoBack 0x800e3a04 (the
  category back to 0, MU_Main.fng; MU_OnlineMenu.fng in major mode 8), messages 0x35F8620B (all
  buttons Idle, the current one Highlight) and 0xABC08912 (Description gets the blurb, FadeIn).
- The PC page's Display rows (SetupDisplay at Speed.exe 0x4d32e0, title 0x2E5C4BD6 "DISPLAY" into
  MenuTitle 0xF3C04E76): 1 Track Map 0xD67D2086 (3-D 0x496817D5, 2-D 0xEAF13F17, Off 0xCCFA),
  2 Units 0x51735C50 (MPH 0x8569AB44, KM/H 0x8569A25F), 3 "Setup Player HUD" 0x16175623,
  4 "Configure Graphics Card" 0x3B35FF73 (PC only), 5 Leader Board 0xA9877C52 (Off / On 0x63C).
  Rows 1, 2 and 5 have values and arrows; 3 and 4 names only (select opens a sub-screen). The
  PC's variables: track map 0x7588ec, units 0x7588f0, leader board byte 0x7588d5.
- Track Map scroll (GC 0x800e1c70 = PC 0x4d0760): left (0x9120409E) 1 -> 3 -> 6 -> 1, right
  (0xB5971BF1) the reverse, any other mode -> 1; select does nothing. The port adds mode 5 between
  2-D and Off, drawn as the literal "Full Map" (PORT; retail's draw passes over mode 5).
- OptionsMenu::NotificationMessage 0x800dfb00 routes left / right / select by the sender
  (OptionName_n, FEHashUpper 0x1AEC7D09 + n - 1) to row n's scroll; back (0x911AB364) switches
  to the selector; help (0xC519BFC3) opens HELP_Generic.fng with the category's text (Display
  0x77331A08).
- GC: OptionsMenu (ctor 0x800df0d8, NotificationMessage 0x800dfb00, Setup 0x800e2464) on
  MU_Options.fng, its selector on MU_OptionsSelector.fng (back 0x911AB364 switches there). The
  category is r13 -0x7378: 0 Audio, 1 Camera, 2 Car, 3 Controller, 4 Display, 6 Trax, 8 Save/Load,
  9 About EA, 10 Trailers (Setup* per category). Setup hides OptionData_n / OptionName_n /
  SelectButton_n / LeftArrow_n / RightArrow_n for n 1..10 and every slider, then the category's
  Setup* fills rows via SetupOption (member-function pairs: scroll, draw).
- PC (Speed.exe): the selector's NotificationMessage 0x4d4610 (0xC407210 = select) sets the
  category 0x735e20 from the button hash and switches to MU_Options_PC.fng (0x4f6360): Audio
  0x0272D751 -> 0, Camera 0x541307A8 -> 1, Car 0x9955 -> 2, Controller 0x7F007E43 -> 3, Display
  0x368A0075 -> 4, SavingOptions 0x689E2E13 -> 8, GameTrailers 0x8816789F -> 10; EATrax 0x58C164C4
  -> 6 and the EA Trax package (table 0x6fb6e8 by 0x758928); Credits 0xFD8A3B6D -> 9 and its own
  package (0x6c23a0). 0x4d44d0 maps each button to its description hash.
- MU_OptionsSelector_PC.fng: buttons Audio, Camera, Car, Controller, Display, EATrax,
  SavingOptions, Credits, GameTrailers (String, flags 0x50000000), Highlight01..09, OPTIONS_TITLE.
- MU_Options_PC.fng: rows OptionNametext_1..10 (x -217) and OptionData_1..10 (x 157), plus_nn /
  minus_nn, VolSlider_Group_1..9, MenuTitle, the help bar.
- The PC Display page (0x4d3xxx, rows set by 0x4d1600 / 0x4d16d0): 1 Track Map (draw 0x4d04b0,
  scroll 0x4d0760; label 0xD67D2086, modes 1 / 3 / 6 as GC, mode var 0x7588ec), 2 Units (0x4d0400 /
  0x4d06e0), 3 and 4 sub-screens (label 0x16175623; scroll 0x4d0850 / 0x4d08b0 on select store the
  row in 0x777cc4; GC SwitchToHUDP1 / P2, MU_OptionsHUD.fng), 5 Leader Board (0x4d0570 / 0x4d0820,
  label 0xA9877C52, OFF 0xCCFA / ON 0x63C).
- Setup Player HUD (MU_OptionsHUD.fng; GC HUDMenu ctor 0x800e5ea4, NotificationMessage
  0x800e5f24, NotifySoundMessage 0x800e6018; PC ctor 0x4d56a9, NotificationMessage 0x4d5be9).
  SwitchToHUDP1 0x800e1dc4 (select 0x0C407210 on the Display page's row 3) keeps the row
  (0x8034c504), sets the player r13 -0x5780 (PC 0x72cd08) to 0 and switches packages; the ctor
  sets the category 0x8034c500 = 4 and draws: title 0x03C458C1 = "Setup Player %d HUD"
  (0xB1DE8511) with player + 1; per row button / value String: Gauges 0x9F6A8DDC / 0x9F6512F5,
  Position 0xE21F6CF5 / 0xE219F20E, Lap Info 0x503362A9 / 0x502DE7C2, Split Time 0xF59A33DB /
  0xF594B8F4, Score 0x1B150B3C / 0x1B0F9055. Toggles print On 0x63C / Off 0xCCFA; the split time
  0 Race Leader 0x6AEE5CCA, 1 Lap Record 0x0988AA9E, 2 Best Lap 0x5D645ACD, 3 Last Lap
  0x640DB893, 4 Off 0xCCFA. Left (0x9120409E) / right (0xB5971BF1) on a toggle flip it; on the
  split time left +1 (4 -> 0), right -1 (0 -> 4). Back 0x911AB364 switches to MU_Options.fng
  (the Display page, on the row it left). Sounds: left 1, right 2.
  Storage, cDisplaySettings (GC 0x8031d020, ctor 0x800b691c: all 1, split 0), player 0 / 1:
  Gauges +0x08 / +0x0c, Position +0x10 / +0x14, Lap Info +0x18 / +0x1c, Score +0x20 / +0x24,
  Split Time +0x30 / +0x34 (leader board +0x04). PC: bytes 0x7588d6..0x7588dd (gauges, position,
  lap info, score; player 0 then 1), words 0x7588e4 / 0x7588e8: PC UserProfile +0x12..+0x19 and
  +0x20 / +0x24, so in the .opt image at +0x13..+0x1a and +0x21 / +0x25.
  RaceStarter::SetOptionsMenuSettings 0x800c2964 (player 1) sets or clears in cPlayerSettings
  +0x10 (0x802f578c, the HUD's settings mask, default 0x755): 0x40 Gauges, 0x100 Lap Info, 0x10
  Position, 0x400 Score, 0x200 Leader Board; +0xdc = Score; +6 (byte) = the split time, which
  SplitTime::Update 0x800af494 switches on (0 ShowRaceLeader, 1 ShowLapRecord, 2 ShowBestLap,
  3 ShowLastLap, other: none). The port: main.c run_hud_options, hud_settings, HUD_SPLIT_MODE.
- Help: HELP_Generic.fng (GLOBALB), GC InfoDialog (OpenModalDialog 0x800ebd78, PostProduce
  0x800ebe14, NotificationMessage 0x800ebf1c). OpenModalDialog pushes it one layer above the
  caller's package with that package's control mask 0. The 0x38-byte InfoDialogConfig is copied
  to +0x4c:
  - +0: the title, to "message_blurb" 0x1E2640FA.
  - +4..+0x20: up to 9 pages, to "TheText" 0x02DD6385.
  - +0x24: the page count.
  - +0x28: the button label, to "button" 0x532BDF3B.
  - +0x2c: the message on accepting the last page; +0x30: on back from the first.
  - +0x34: pages are printf'd strings (no caller seen).
  Accept (0x406415E3) moves to the next page, back (0x911AB364) to the previous. Accept on the
  last page or back on the first pops the dialog (sound 6) and sends that message down. Every
  caller builds {0x00169268 "Help", text, 1 page, 0x639 "OK"} after sound 13 (SUMMON_HELP).
  The texts:
  - MenuScreen::BaseNotify 0x80105aa4 opens on 0xC519BFC3 when +0x38 is set. The ctor 0x801058fc
    fills +0x38 from ScreenConstructorData +0xc: the screen table's at .data 0x802bd2cc (0x14 a
    row: package, create function, 2 words, help). The port has the rows as k_screenHelp.
  - OptionsMenu 0x800e002c, by category: Camera 0x7F81EB3B, Controller 0x002770D6, Display
    0x77331A08, Saving 0x6580B9B5, Trailers 0x7A340C18, others 0x995EBAE4.
  - GarageScreen 0x80116178: career 0xBA52BDE1. Otherwise by GarageManager::GetPrevScreen:
    MU_MainMenuCarCustomize.fng 0x73A2DBF9, anything else 0x59679D4B.
  - QRCarSelectScreen ctor +0xa0: online (major mode 8) 0x6C40847C, else 0x4A9C06B2.
  - QRTrackSelectScreen 0x800c9704: tournament 0xC2DBCE3C, else 0xFA6E1231.
  The port: main.c help_dialog_open, help_dialog_input, screen_help. Its ZL is the help key; A
  or a tap on OK accepts, B is back.
- The cut full-screen map (mode 5): see ingame_packages.md, "Where the modes are picked". The
  port offers it as an extra Track Map value, "Full Map" (PORT, the user's request).

## Loading screen (PC_Loading.fng, LoadingScreen), #95

**Raw packages.** The global packs hold FEng packages a second way: chunk `0x30203`, whose payload
is the `FEn\xE7` package itself, uncompressed (`FEn\xE7`, size, `PkHd`; the name at PkHd + 0x20).
GLOBALB (`GLOBALB.BUN`, and `GlobalB.lzc` once decompressed) holds `Loading.fng`,
`PC_Loading.fng`, `ScreenPrintf.fng` and `Chyron.fng`; `GLOBALA.BUN` holds `DiscError.fng` and
`loading_boot.fng`. The port's `load_screen` looks for them in GLOBALB after FrontB's `0x30210`
chunks.

**Which package.** The PC shows `PC_Loading.fng` wherever the GameCube shows `Loading.fng`:
`LoadGlobalChunks` pushes it on the idle list (Speed.exe 0x448650), and the game flow starts it
at BeginLoadingFrontEnd (0x448b77), BeginLoadingTrackCommon (0x4492c5) and
BeginUnloadingTrackSpecific (0x449a10, state 7), and RCStateLoading (0x422eb0) on a restart. Its
screen table entry (0x6f9e74) builds the same LoadingScreen as the GameCube's (ctor 0x4dd290).
**The PC never shows `loading_boot.fng`:** its one reference is the pop in
EndGameFlowLoadingTrackSpecific (0x4498a4); the GameCube's BootLoadingScreen (0x8004a040) has no
PC counterpart.

**Objects.** `PC_load` (820 x 820, `PC_load.tga`); `Generic_Loading_Group` (the chrome bar and
`generic_loading_bar`, whose looping INIT script is the moving bar); the hidden `PC_config_text`
group of key names; and `Game_Tips` (0x164E7598): `LoadingBack`, `GAME_TIP_IMAGE` (0xA681F007,
512 x 256), `DragBlurb_A` (0x30E5F8D4) and `DragBlurb_B` (0x30E5F8D5). The GameCube's
`ControllerConfigBG`, `LoadingText`, `LoadingBlinker`, `DragBlurb_LOADING` and the controller
images are not in the PC package, so the ctor's calls on them do nothing there.

**The ctor** (GC 0x800ec0f4) switches on the game flow state (TheGameFlowManager 0x803067ec):
states 1, 7 and 8 show the controller config (0xD62A60EB, 0x98BEBD28; absent on PC); 2, 4 and 5
take a tip from GetGameTipToShow; 6 (racing: a restart) shows the screen without a tip. Then
DisplayGameTip (GC 0x800ec738, PC 0x4ddfa0) sets the tip's picture (`GAME_TIP_IMAGE`, a texture
from `DYNTEX.BIN`) and its two strings. The PC's drag tip (id 4) uses text 0x70C47A47 where the
GameCube uses 0x5E7DE10D.

**Game tips.** GameTipInfoTable (GC 0x802bc810, PC 0x6fa290, the same 22 entries of 0x24
bytes): +0 name, +4 id, +8 texture, +0xc / +0x10 the two texts, +0x14 priority, +0x18 most
shows (0 no limit), +0x1c times shown, +0x20 enabled. GetGameTipToShow scores each enabled tip
still under its limit as priority << 8 | (255 - shown), takes the first highest, and counts it
shown (mod 255). EnableQuickRaceGameTips (0x800ede38, from StartRace 0x800c46c4) enables, by race
type: drift 3 and 0x14, drag 4 and 0x14, lap knockout 7, tournament 9; 8 when the car's nitrous
is upgraded (GameTipHasUpgradedNitrous 0x800edd80); and 0xe to 0x12 always.
EnablePostRaceGameTips (0x800ee058) runs from the pause menu's Restart and from committing a
race's results.

**Port layout (PORT).** The whole package on the top screen, scaled to its height; the Game_Tips
group (picture and text) on the bottom screen, and with no tip the boot screens' UG1 logo
(NFSU_LOGO) there instead (the user's request). With a tip, the bottom screen also gets `PC_load`'s
lower part as its background, cropped to v 0.37..0.79 (below the logo baked into PC_load.tga; the
picture ends about v 0.8) and stretched to the screen; without one it stays black (the user,
2026-11-23; main.c ld_draw_bottom_bg). Retail loads on a thread and draws the screen
every frame; the port loads on the main thread, so the frames are drawn between the load's steps
and pumped from inside its reads (`loadpump.c`, from NFSU2-3DS), which keeps the bar moving.
carbuild.c, jdlz.c and texpack.c (its container scan) also call the pump from their long CPU
loops. main.c logs any stretch of a load over 400 ms with no new frame, naming the main.c line
of the last step frame.
