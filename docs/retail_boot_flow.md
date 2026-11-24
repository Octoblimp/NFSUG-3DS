# Retail boot and game flow (TASKS.md #16)

How the UG1 GameCube build (`Gamecube Files/Speed.elf`) gets from `main` to the main menu, with
addresses. The port follows this order. PC-only differences, from the `Speed.exe` strings, are
marked **PC**. Traced with `tools/gc_disasm.py` and `tools/gc_fnstrings.py`.

## 1. `main` (0x800477e4)

1. `InitializeEverything(argc, argv)` (0x800476e8). See §2.
2. `RaceStarter::StartSkipFERace` (0x800c4d28): debug skip-front-end path. The port skips it.
3. `GameFlowManager::LoadFrontend` (0x80048cf4): `SetSingleFunction(BeginGameFlowLoadingFrontEnd)`.
4. `MainLoop()` (0x80047aa4). `GameFlowManager::Service` (0x80048c7c) runs the queued function.
5. `LoadSaveGame::End`.

## 2. `InitializeEverything` (0x800476e8), in order

| # | Call | Notes for the port |
|---|---|---|
| 1 | `InitPlatform` | 3DS: gfx, heap (copied NFSU2-3DS platform layer) |
| 2 | `GetLongGameVersionNumberString`, `DemoDiscManager::Init` | demo disc only: skip |
| 3 | `bPListInit` x2, `InitConfig`, `InitJoylog`, `SeedRandomNumber` | |
| 4 | `LoadConfig("Config.bin")` | GC config, no PC counterpart in the data: defaults |
| 5 | `InitQueuedFiles`, `emEventManagerInit`, `eMathInit`, `InitJoystick` | |
| 6 | `eInitEngine`, `InitDisplaySystem`, `afxInit` | renderer |
| 7 | `InitResourceLoader` (0x80048328) | ResourceFile list (see `formats/empty_files.md`) |
| 8 | `InitializeSoundDriver` | |
| 9 | `FEngInitSystem` (0x80103964) | FEng |
| 10 | `LoadGlobalAChunks` (0x80048f8c) | §3 |
| 11 | `InitBigFiles` (0x80047668) | `NFSUNDER\BIGFILE.VIV` / `ZDIR.BIN`: GC disc only, absent on PC |
| 12 | `LoadGlobalChunks` (0x80048fe4) | §4 |
| 13 | `InitializeSoundLoad`, `InitCarInfo`, `InitStandardModels`, `InitFrontendDatabase`, `InitCarLoader`, `InitStomper`, `InitWorldEntityTypes`, `InitSpaceNodes` | |
| 14 | `JoyloggableLoadSaveGame::Initialize` | |

## 3. `LoadGlobalAChunks` (0x80048f8c)

1. `LoadEmbeddedChunks(<GLOBALA image>, 0x10000, "embedded_globalA")`. On GC the GLOBALA
   chunks are linked into the ELF at 0x8029f200. **PC:** the file `GLOBAL\GLOBALA.BUN` (147,456
   bytes).
2. Wait for `IsResourceLoadingComplete`.
3. `BootLoadingScreen` (0x8004a040): start `loading_boot.fng`, and hide `Legal_blurb` when
   `GetBuildRegion() == 0`. Then `FEngUpdate` and `eDisplayFrame`.
   **PC:** no counterpart. Speed.exe never pushes `loading_boot.fng`; its one reference is a pop
   (0x4498a4). The port skips this step.
4. `InitLocalization`, then `LoadCurrentLanguage` (0x801b3f58), which calls
   `SetCurrentLanguage(GC_GetOSLanguage())`. That reads the whole language file (`bOpen`,
   `bRead`), swaps the chunk headers, and calls `LoadChunks(..., "Language")`, which runs
   `LoaderLanguage` (0x801b4288).
   **PC:** `LANGUAGES\ENGLISH.BIN` (+ `LANGUAGES\LANGUAGETEXTURES.BIN`).

## 4. `LoadGlobalChunks` (0x80048fe4)

In order, all `LoadResourceFile(name, 1, …)` unless noted:

1. `GLOBAL\GLOBALB.LZC` (flags 9), renamed `GLOBAL\GLOBALB.BUN` once queued.
2. `CARS\EXHAUST\GEOMETRY.BIN` (`ExhaustModelPackFilename`)
3. `CARS\BRAKES\GEOMETRY.BIN`
4. `CARS\BRAKES\TEXTURES.BIN`
5. `CARS\PLATES\GEOMETRY.BIN`
6. `CARS\PLATES\TEXTURES.BIN`
7. Wait for all of them.
8. `eLoadStreamingTexturePack("GLOBAL\DYNTEX.BIN")`, wait, then preload one texture
   (hash 0xAB0E…) with `eLoadStreamingTexture`.
9. `FEngPushPackage("Loading.fng")`, permanent, idle list. Push `Chyron.fng`, make it permanent,
   then pop it. Then `eDisplayFrame`.
   **PC:** `PC_Loading.fng` in place of `Loading.fng` (Speed.exe 0x448650). Both are raw `0x30203`
   packages in GLOBALB (frontend_formats.md, "Loading screen").
10. Streaming packs: `GLOBAL\HUDTEX.BIN`, `CARS\TEXTURES.BIN`, `CARS\WHEELS\TEXTURES.BIN`
    (textures), and `CARS\WHEELS\GEOMETRY.BIN` (solids). Wait for all.

The small-data name pointers sit at r13 = 0x803c86c0: -0x7970 is `CARS\WHEELS\GEOMETRY.BIN`, and
-0x796c to -0x794c are listed above.

## 5. Front-end load (game-flow state machine)

`GameFlowStateNames` is at 0x802b67fc. `BeginGameFlowLoadingFrontEnd` sets state 1.

1. **`BeginGameFlowLoadingFrontEnd`** (0x80049338):
   - `StartLoadTimeDisplay(3, "Load")`, `RaceParameters::InitWithDefaults`.
   - `FEngStartInteraction("Loading.fng")` if it is not already pushed (**PC:**
     `PC_Loading.fng`, 0x448b77; the port's `ld_open`, TASKS.md #95).
   - Load `FRONTEND\FRONTA.BUN` (empty, no callback).
   - Load `FRONTEND\FRONTB.LZC` (flags 9), renamed `FRONTB.BUN`, with callback Part1.
2. **Part1** (0x800492d0): load `FRONTEND\ROAD_SEGMENT.BIN`, callback Part2.
3. **Part2** (0x8004927c): `LoadLocalizedSpeech`, then `LoadAemsFrontEnd(cb Part3)` (front-end
   sound banks).
4. **Part3** (0x80049230): queue `EndGameFlowLoadingFrontEnd`.
5. **`EndGameFlowLoadingFrontEnd`** (0x80049418):
   - `eFixUpTables`, `ClearLoadTimeDisplay`, `InitCarEffects`, `InitGarageCarLoaders`.
   - Pop `Loading.fng` and `loading_boot.fng` (**PC:** `PC_Loading.fng`, 0x448c8d).
   - **`StartFEngFrontend`** (0x801039b0), then set the state.

## 6. `StartFEngFrontend` (0x801039b0) and the boot screens

`InitBootFlowManager` (0x800ecd20) creates the `BootFlowManager` (0x800ecafc). It picks the NTSC
or PAL table and calls `FEngSetFirstFrontendScreen`. If the first screen is not `MU_Garage.fng`,
it calls `FEngStartInteraction(first)`.

| Table | Screens |
|---|---|
| NTSC (0x802bc76c) | `MemCardBoot.fng`, `LS_EAlogo.fng`, `LS_PSAMovie.fng`, `LS_IntroFMV.fng`, `LS_Splash.fng` |
| PAL (0x802bc784) | `MemCardBoot.fng`, `LS_EAlogo.fng`, `LS_THXMovie.fng`, `LS_Disclaimer.fng`, `LS_IntroFMV.fng`, `LS_Splash.fng` |

Each screen hands over to the next with `ChangeToNextBootFlowScreen` (0x800ecd98). After
`LS_Splash` (press Start) comes `MU_Main.fng`, the main menu (#43). Movies are covered in
`formats/mad.md`.

## Port order for the first boot (#42–#43)

GLOBALA -> ENGLISH.BIN (+ LANGUAGETEXTURES) -> GLOBALB.lzc -> DYNTEX/HUDTEX -> FRONTB.lzc
-> ROAD_SEGMENT -> `MU_Main.fng`.

For the first pass, the boot screens (MemCardBoot, movies, Splash) are logged and skipped until
#50 and #51. The car packs, speech and AEMS banks are deferred to #60 and #75. Each is logged as
"not yet", never faked.
