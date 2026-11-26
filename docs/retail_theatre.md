# Retail movie theatre, movie viewer, StatusMenu and InGameDialogBox

Source: GC `Speed.elf` (symbols), cross-checked against PC `Speed.exe` strings/xrefs and the
packages in `FrontEnd/FrontB.lzc` / `Global/InGameB.lzc` (tools/fng_extract.py + fng_parse.py).
All addresses are GC unless marked PC.

## Summary

| Screen / package | Class | Reachable in retail? |
|---|---|---|
| `MU_UG_MovieTheaterViewer.fng` | `UndergroundTheatreViewer` | **Yes**, only from Quick Race mode select, for the Drag and Drift tutorial movies |
| `MU_UG_TheatreScreen.fng` | `UndergroundTheatreScreen` | **No** - cut. No ctor linked, no screen-factory entry, no package in the data, nothing switches to it |
| `MU_UG_StatusMenu.fng` | (none) | **No** - cut. Only the theatre's back button names it; no class, no package |
| `MU_UG_InGameDialogBox.fng` | (none; driven by `RaceCoordinator`) | **No** - the tutorial race state that uses it is never entered |

The career "movie theatre" (replay story movies) is therefore **not a retail feature**: the
code that remains is a leftover of a cut screen. The only working piece is the viewer, which
plays `DRIFT` / `ENG_DRAG`.

## Function and data addresses

| Address | Symbol |
|---|---|
| 0x800d2044 | `UndergroundTheatreScreen::ScrollMovies(uint msg)` |
| 0x800d21cc | `UndergroundTheatreScreen::Redraw()` |
| 0x800d23f0 | `UndergroundTheatreScreen::NotificationMessage` |
| 0x800dd94c | `UndergroundTheatreScreen::~UndergroundTheatreScreen` |
| 0x800dd97c | `UndergroundTheatreScreen::NotifySoundMessage` |
| 0x802de838 | `_vt.24UndergroundTheatreScreen` (only the dtor references it: there is no ctor and no `CreateUndergroundTheatreScreen`) |
| 0x800d2560 | `UndergroundTheatreViewer::UndergroundTheatreViewer(ScreenConstructorData*)` |
| 0x800d267c | `UndergroundTheatreViewer::~UndergroundTheatreViewer` |
| 0x800d26e4 | `UndergroundTheatreViewer::NotificationMessage` |
| 0x800dd9c0 | `UndergroundTheatreViewer::NotifySoundMessage` -> `FilterSoundForMovieViewer` 0x80106110 |
| 0x800d277c | `CreateUndergroundTheatreViewer` (`new(0x40)` + ctor) |
| 0x802de810 | `_vt.24UndergroundTheatreViewer` |
| 0x802bd894 | `ScreenFactoryData` entry: `"MU_UG_MovieTheaterViewer.fng"` -> 0x800d277c |
| 0x801b444c | `GetLocalizedMovieFilename(const char*)` |
| 0x802c6e28 | `MovieNameTable` (22 rows x 0x48) |
| 0x80102c94 | `CalculateMovieFilename(char*, int, const char*)` -> `"%sMOVIES\%s%s"`, prefix `""` (0x8027b870), suffix `".mad"` (0x8027b874) |
| 0x80104794 | `FEngSetMovieName(FEMovie*, const char*)`: copies the name to FEMovie +0x24 (0x100 max), sets flag 0x400000 at +0x1c |
| 0x801bbae8 | `MovieUpdate()`: sends 0xC3960EB9 (movie finished) |
| 0x801b6d7c | `FECareerManager::IsMovieUnlocked(const char*)` |
| 0x801b5568 | `EventDesc::HasMovie(const char*)` |
| 0x802bbe3c | `MovieInfos[17]` (0xc each) |
| 0x803c1300 | `MovieIndexForTheatre` (r13 -0x73c0) - written by the theatre, **read by nobody** |
| 0x803c1304 | `UnlockAllMovies` (r13 -0x73bc), initial 0 |
| 0x803c1308 | `HackHackCoughGamemode` (r13 -0x73b8), initial 0xFFFFFFFF - the viewer's movie selector |
| 0x800db9f0 | `GetScreenType(uint pkgHash)` (FE sound screen types); `CommonScreens` 0x8033f314 is filled in `__static_initialization_and_destruction_0` 0x800dc114 and includes the hashes of `MU_UG_StatusMenu.fng` (0x800dcaf8) and `MU_UG_TheatreScreen.fng` (0x800dcb08). This is the **only** other reference to those two package names. |

## UndergroundTheatreViewer (MU_UG_MovieTheaterViewer.fng) - the reachable part

### Entry point

`QRModeSelectScreen::NotificationMessage` 0x800c5b7c, message **0xC519BFC1**
(`PadButtonHash[11]`, 0x802bd238; the port maps it to L2 in `qrm_message`):

```c
mode = FindRaceMode(this, obj)->type;      // +8
if (mode != 5 /*drag*/ && mode != 6 /*drift*/) return;
HackHackCoughGamemode = mode;              // r13 -0x73b8
FEngSwitchPackages(pkg, "MU_UG_MovieTheaterViewer.fng");
```

Nothing else opens the viewer except the cut theatre screen (below). `GameMainMenuScreen::
NotificationMessage` 0x800c1198 and `UndergroundMenuScreen::MakeChoice` 0x800f85c4 do not
reference the theatre or viewer at all (UndergroundMenu's choices are: 0xA936C3A2 customize,
0x001C8ACE save, 0x74FD9DE5 rank, 0xF20E404A stats, 0xD6D4315D map, 0xF9A69DBE magazine).

### Constructor 0x800d2560

```c
MenuScreen::MenuScreen(sd);
this->+0x3c = 0;                               // "GarageMain was up"
if (FEngIsPackagePushed("GarageMain.fng")) { this->+0x3c = 1; FEngPopPackage("GarageMain.fng"); }
name = HackHackCoughGamemode == 6 ? "DRIFT" : HackHackCoughGamemode == 5 ? "ENG_DRAG" : "";
FEngSetMovieName(FEngFindObject(pkg, 0x5415FF79 /* "carsel", the FEMovie */),
                 GetLocalizedMovieFilename(name));
if (GetCurrentLanguage() == 5 || == 6) {       // Dutch / Swedish: English movie + subtitles
    FEngSetVisible(0x58D36DA2 /* "SubTitleString" */);
    PlaySubTitlesToFEString(name, FEngFindString(pkg, 0x58D36DA2));   // 0x801c4abc
} else
    FEngSetInvisible(0x58D36DA2);
```

Note `MovieIndexForTheatre` is **not** used: with any other `HackHackCoughGamemode` the
viewer would get an empty movie name. So even if the theatre screen existed, it could not
have played its selected movie through this viewer.

### Package contents (PC FrontB.lzc)

Two objects: `SubTitleString` (String, hash 0x58D36DA2, font ConduitMdITC_TT21i) and
`carsel` (FEMovie, type 7, hash 0x5415FF79, ~646 x 477, i.e. full screen; default
resource `\Speed\World\Global\Movies\carsel.avi`, replaced by `FEngSetMovieName`).

### NotificationMessage 0x800d26e4

| Message | Action |
|---|---|
| 0x406415E3 (PAD_ACCEPT) | `FEngSwitchPackages(pkg, "MU_QuickRaceModeSelect.fng")` |
| 0x911AB364 (PAD_BACK) | same |
| 0xC3960EB9 (movie finished, from `MovieUpdate`) | same |
| 0xC98356BA (tick) | if language 5 or 6: `UpdateSubTitles()` 0x801c4b90 |

So A, B and the movie's end all return to Quick Race mode select.

### Destructor 0x800d267c

If +0x3c was set and `"GArageMain.fng"` is not pushed, `FEngPushGarageMainPackage()` -
restores the garage backdrop popped by the ctor.

### Sound

`FilterSoundForMovieViewer` 0x80106110 returns 0 (silent) for FrontendSoundEvent 1, 2, 3, 4
(the four scroll directions), passes every other event through.

### Movie filename

`GetLocalizedMovieFilename(name)` 0x801b444c: for row r = 0..21 of `MovieNameTable`
(row = 0x48 bytes = 9 {int lang, const char* name} pairs), if `bStrICmp(row[0].name, name)
== 0`, return the pair whose lang == `GetCurrentLanguage()`; if nothing matches, return
`name` unchanged. Languages: 0 eng, 1 fre, 2 ger, 3 ita, 4 spa, 5 dut, 6 swe (pairs 7, 8 are 0).

| Row | eng | fre | ger | ita | spa | dut/swe |
|---|---|---|---|---|---|---|
| 0 | logo_eng | logo_fre | logo_ger | logo_ita | logo_spa | logo_dut / logo_swe |
| 1 | ENG_DRAG | FRE_DRAG | GER_DRAG | ITA_DRAG | SPA_DRAG | DUT_DRAG / SWE_DRAG |
| 2 | DRIFT | FR_DRIFT | GR_DRIFT | IT_DRIFT | SP_DRIFT | DRIFT |
| 3-21 | 01_DAY, 02_FAN, 02_FAN_E, 02_FAN_S, 04_GUM_S, 04_GUM_E, 05_ENG, 06_SAM, 07_GOD, 08_EDD, 09_GBE, 11_PNK, 12_BUD, 13_KIT, 14_MUT, 15_DIK, 16_RES, 17_MET, 19_FIN | `FR`/`GR`/`IT`/`SP` + name (8-char form, e.g. FR02FANE) | | | | English name |

The FEMovie then resolves the file through `CalculateMovieFilename` 0x80102c94:
`"" + "MOVIES\" + name + ".mad"`. English US data: `Movies/drift.mad`,
`Movies/eng_drag.mad` (about 27 MB each; tools/mad_check.py --bars: no letterbox, top 0 /
bottom 0).

## UndergroundTheatreScreen (MU_UG_TheatreScreen.fng) - cut

Evidence it is unreachable:
- No constructor or `Create...` function in the GC symbols; the vtable 0x802de838 is only
  referenced by the dtor. `ScreenFactoryData` 0x802bd2a4 has no entry for the package.
- The only reference to the string `"MU_UG_TheatreScreen.fng"` (0x802782a8) is the FE-sound
  `CommonScreens` hash list. Same on PC: the only code reference (0x68bd10) is the matching
  hash-list initialiser.
- `MU_UG_TheatreScreen.fng` is not in `FrontB.lzc` / `InGameB.lzc`, and the thumbnails
  `ICON_FMV_01..17` were not found in the front-end data.

What the leftover code shows (useful only if the port wants this as a PORT extra):

### Layout (fields; ctor missing so their initial values are unknown)

| Field | Meaning |
|---|---|
| +0x3c | first visible row (scroll) |
| +0x40 | last selectable row |
| +0x44 | visible rows |
| +0x4c | column, 0..1 |
| +0x50 | row |
| +0x54 | movie count (17 = `MovieInfos` length) |

Selected index = `row * 2 + column`.

### `MovieInfos` 0x802bbe3c: {u32 titleLangHash, const char* thumb, const char* movie}

| # | Movie | Thumb | Title (English.bin) |
|---|---|---|---|
| 0 | 01_DAY | ICON_FMV_01 | 0x33E58C46 "Go Race!" |
| 1 | 02_FAN_e | ICON_FMV_02 | 0xC2D3016C "Your Fantasy?" |
| 2 | 02_FAN_s | ICON_FMV_03 | 0xE37B3A3A "Get You Races." |
| 3 | 04_GUM_e | ICON_FMV_04 | 0x5CC77AEE "Car Customization" |
| 4 | 04_GUM_s | ICON_FMV_05 | 0x5CC77AEE (same) |
| 5 | 05_ENG | ICON_FMV_06 | 0x3D3A2ECA "Engine of Darkness" |
| 6 | 06_SAM | ICON_FMV_07 | 0x3F8F576B "Samantha's Upgrades" |
| 7 | 07_GOD | ICON_FMV_08 | 0x41E4800C "Eddie: Race God" |
| 8 | 08_EDD | ICON_FMV_09 | 0x4439A8AD "Wrath of Eddie" |
| 9 | 09_GBE | ICON_FMV_10 | 0x468ED14E "The Good, the Bad, the Eddie" |
| 10 | 11_PNK | ICON_FMV_11 | 0x80DFC907 "At the track" |
| 11 | 13_KIT | ICON_FMV_12 | 0x858A1A49 "Goodbye Samantha" |
| 12 | 14_MUT | ICON_FMV_13 | 0x87DF42EA "Samantha's Cute Car" |
| 13 | 15_DIK | ICON_FMV_14 | 0x8A346B8B "Game Over" |
| 14 | 16_RES | ICON_FMV_15 | 0x8C89942C "This is Respect" |
| 15 | 17_MET | ICON_FMV_16 | 0x8EDEBCCD "Legend of Metal" |
| 16 | 19_FIN | ICON_FMV_17 | 0x93890E0F "Legend Ascendent" |

(Titles are "Title^^description" strings.) `12_BUD` is not in the list.

### Redraw 0x800d21cc

For each visible row r (0..+0x44) and column c (0..1), slot n = r*2+c+1, index
i = (+0x3c + r)*2 + c:
- `FEPrintf(pkg, FEngHashString("MOV_NUMBER_%02d", n), "%2d", i + 1)`
- image `FEngHashString("MOVTHUMB%02d", n)`: script `"HighLight"` if i is the selection,
  else `"UnHighLight"`; if i < count: `FEngSetTextureHash(img, FEngHashString(MovieInfos[i].thumb))`
  and visible, else invisible.

Then for the selection s: if s < count, `FEPrintf(0x2F2FA80B, "%s", MovieInfos[s].movie)` and
`FEngSetLanguageHash(FEngFindString(0xAC340CA7), MovieInfos[s].titleLangHash)`; otherwise both
strings are set to `""`.

### ScrollMovies 0x800d2044 (msg)

| Msg | Effect | Sound |
|---|---|---|
| 0x9120409E (left) | column-- if > 0 | 1 |
| 0xB5971BF1 (right) | column++ if < 1 | 2 |
| 0x72619778 (up) | row-- if > 0; top = min(top, row) | 3 |
| 0x911C0A4B (down) | row++ if < +0x40; if row >= top + visible: top++ | 4 |

Redraw + `MakeFrontendSound(pkg, n)` only if column or row changed. The screen's
`NotifySoundMessage` 0x800dd97c mutes events 3 and 4 (handled here) and passes the rest to
`FilterSoundForMenu`.

### NotificationMessage 0x800d23f0

| Msg | Action |
|---|---|
| 0x911AB364 (back) | `FEngSwitchPackages(pkg, "MU_UG_StatusMenu.fng")` |
| 0x406415E3 (accept) / 0x0C407210 (button click) | s = row*2+col; `MovieIndexForTheatre = s`; if s < count and (`IsMovieUnlocked(&TheCareer, MovieInfos[s].movie)` or `UnlockAllMovies`): `FEngSwitchPackages(pkg, "MU_UG_MovieTheaterViewer.fng")` |
| 0x72619778 / 0x911C0A4B / 0x9120409E / 0xB5971BF1 | `ScrollMovies(msg)` |
| 0xC519BFBF (`PadButtonHash[9]`) | if `CanCheatToUnlock()` (0x800b8e44, always 1): `UnlockAllMovies = 1` |

### Unlock rule: `IsMovieUnlocked` 0x801b6d7c

```c
if (IsUnlockEverythingEnabled()) return true;      // 0x800b8e2c
for (i = 0; i < GetMaxNumberOfEvents(); i++) {
    d = GetEventDesc(i);
    if (d && d->HasMovie(name)) return GetEventState(i) == 2;   // first match: won
}
return true;                                        // no event owns it: unlocked
```

`EventDesc::HasMovie` 0x801b5568 checks the three movie names, **always using the length of
+0xac** (`bStrNCmp(field, name, strlen(+0xac))`):

1. +0xac (pre-race movie) non-empty and matches -> true
2. else +0xc4 (win movie) non-empty and matches -> true
3. else +0xb8 (lose movie) non-empty and matches -> true

Retail quirk: for an event whose +0xac is empty, the compare length is 0, so any non-empty
+0xc4 / +0xb8 "matches" every name; the first such event decides every movie that no earlier
event claimed. A port that wants the intended behaviour should compare full names. In the port
the career state is `g_userProfile.state + UP_S_CAREER`; `career_event_desc(i)` and
`career_event_state(career, i)` (userprofile.c) are `GetEventDesc` / `GetEventState`.

## MU_UG_StatusMenu.fng - cut

Only two references: the theatre's back button (above) and the `CommonScreens` sound list
(0x800dcaf8; PC 0x68bcef). No class, no factory entry, no package in the data. It was
presumably the career status hub that held the theatre; nothing in the shipped game opens it.

## MU_UG_InGameDialogBox.fng - unreachable

The package exists (InGameB.lzc). Its only user is
`RaceCoordinator::RCStateTutorialCallback` 0x8002200c (`RCStateCallbackTable` 0x802b6200,
state 11 `RCSTATE_TUTORIAL`):

| RCMessage | Action |
|---|---|
| 1 RC_ACTIVATE | `TellPlayersToPause()`, `FEngStartInteraction`, set string `"SAM_Blurb"` (FEHashUpper) in the package to language hash RaceCoordinator +0x34 |
| 2 RC_UNACTIVATE | `FEngStopInteraction("MU_UG_InGameDialogBox.fng")`, `TellPlayersToUnPause()` |
| 16 RC_REQUEST_CLOSE_TUTORIAL | `ChangeState(+0x30)` (the state to return to), `EAXSound::StopSpeechStream`, `ExitPauseMenu` |

But no code calls `ChangeState(11)`, and `RC_REQUEST_OPEN_TUTORIAL` (15) in
`RCStateRaceInProgressCallback` 0x80021d10 only calls `FERaceEvent::GetEventNumber` and
discards the result - a stub. No code posts message 15 or 16 with an immediate either. So the
in-race Samantha tutorial dialog (with `Tutorial2SpeechMap` 0x802bc6d0, also unreferenced) was
cut; the game uses loading-screen game tips (`GameTipInfoTable`) instead.

## What the port needs

1. **Quick Race tutorial movies** (the only retail behaviour). In `qrm_message`, message
   0xC519BFC1 on mode type `QR_DRAG` (5) / `QR_DRIFT` (6): remember the type, go to
   `MU_UG_MovieTheaterViewer.fng`. The viewer plays `ENG_DRAG` or `DRIFT` full screen and
   returns to `MU_QuickRaceModeSelect.fng` on A, B or the movie's end. The existing helper
   fits:

   ```c
   static bool ug_play_movie(const char* screen, const char* name,
                             C3D_RenderTarget* top, C3D_RenderTarget* bot);
   // builds "MOVIES/<name>.MAD", MovieScreen {screen, file, cropTop 32, cropBottom 32,
   // skippable true, back false, leadIn 0}, then run_movie_screen()
   ```

   but its crop is fixed at 32/32 for the career clips; DRIFT and ENG_DRAG have no letterbox
   (0/0), and retail's viewer also ends on back. So either add crop/back parameters or build
   a `MovieScreen {"MU_UG_MovieTheaterViewer.fng", "MOVIES/DRIFT.MAD", 0, 0, true, true, 0}`
   and call `run_movie_screen` directly. English only: subtitles are Dutch/Swedish only.
   Retail also pops `GarageMain.fng` (the 3D garage backdrop) for the movie and pushes it
   back in the dtor.
2. **Staging**: tools/stage.py does not copy `MOVIES/DRIFT.MAD` / `MOVIES/ENG_DRAG.MAD`
   (PC `Movies/drift.mad`, `Movies/eng_drag.mad`, about 27 MB each).
3. **Theatre screen**: not retail; there is no package to load. If wanted as a PORT extra, it
   would need its own layout (no FNG exists), using `MovieInfos` (17 entries above) with the
   `IsMovieUnlocked` rule and `ug_play_movie(..., MovieInfos[i].movie, ...)` (the career
   clips' 32/32 crop applies). There is no retail entry point to hang it on.
4. **StatusMenu / InGameDialogBox**: nothing to port.
