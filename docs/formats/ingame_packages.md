# The race's FE packages: GLOBAL/INGAMEB.LZC (and INGAMEB.BUN)

Checked against UG1 GC `Speed.elf` and PC `Speed.exe` (2026-11-14, TASKS.md #61).

## Load

`BeginGameFlowLoadingTrackCommon` (Speed.elf 0x8004985c), the start of every race:

1. `LoadResourceFile("GLOBAL\INGAMEA.BUN", 3, ...)`, waited on. The PC file is 0 bytes
   (empty by design, docs/formats/empty_files.md).
2. `LoadResourceFile("GLOBAL\INGAMEB.LZC", 3, 9, GameFlowLoadingTrackCommonPart1)`, with
   `"GLOBAL\INGAMEB.BUN"` copied into the request's +0x18. That is the file loaded after it, its
   textures.

`BeginGameFlowUnloadingTrackCommon` unloads both at the race's end.

The port (main.c `qr_run_race`) loads INGAMEB.LZC and INGAMEB.BUN (1.6 MB, the HUD's textures)
before the first race and keeps both loaded (PORT).

## Contents

INGAMEB.LZC is JDLZ, like FRONTB.LZC. It holds 18 FEng packages, each JDLZ-compressed on its own
(tools/fng_extract.py lists them):

| Package | What it is |
|---|---|
| HUD_SingleRace.fng, HUD_Drift.fng, drag_HUD_test.fng, 2PHudTop.fng, 2PHudBot.fng | the race HUDs |
| MU_Pause.fng (GC), MU_Pause_PC.fng (PC) | the pause menu |
| MU_PauseConfirm.fng | its confirm dialog (GenericDialog's objects: text 0x1E2640FA, buttons 0xB8A7C6CC / 0xB8A7C6CD) |
| PreRaceStats.fng, PostRaceMenu.fng, PostRaceResults.fng, PostRaceStats.fng, MU_PostRaceConfirm.fng, RewardPopup.fng | before and after the race |
| MU_UG_InGameDialogBox.fng, MU_ONLINE_WAITING.fng, PC_menubar.fng, StyleAnimator.fng | dialogs, online, the PC menu bar, drift style |

MU_PauseOptions_PC.fng and Pause_DragOptions.fng are not in INGAMEB.LZC. INGAMEB.BUN holds
uncompressed FEng packages as 0x30210 chunks (from 0x161400), and MU_PauseOptions_PC.fng is one
of them (its PkHd at file offset 0x17e290). Speed.exe's screen table has it at 0x6f9f50.

## MU_Pause_PC.fng (PC)

- **Constructor:** Speed.exe's screen table, entry 0x6f9f3c, gives ctor 0x4cd5b0 -> 0x4cd660 and
  vtable 0x6c41c8.
- **Setup 0x4cdea0:** hides OptionName_1..5 (objects 0x1AEC7D09..0D). Then, by mode, either
  0x4ce120 (mode 1) or 0x4ce370 (modes 2, 3, 5) shows rows 1-4. Each row's label comes from
  GetLocalizedString (0x59fb80); when the string is missing it falls back to 0xC01A6F63
  "Not Translated Properly".

| Row | Label | Handler | Action |
|---|---|---|---|
| OptionName_1 | 0xF6601088 "Resume Race" | 0x4cdc40 | flag +0x6c -> RCPostMessage(6, 1) |
| OptionName_2 | 0x80833FC2 "Restart" (0x4cdb60) | 0x4cdcf0 | MU_PauseConfirm.fng: text 0xE1A57D51 "Restart Race? ...", OK 0x639, message 0xE1A57D51, Cancel 0x541389E5, back 0x7F9CCC8F, Cancel current |
| OptionName_3 | 0xB34993C9 "Options" (0x4cda80) | 0x4cdca0 | flag +0x6f -> the options package |
| OptionName_4 | 0x2086FD56 "Leave Race" | 0x4cddb0 | MU_PauseConfirm.fng: text 0x7D11E4D1 "Quitting out of a race counts as a loss ...", OK, message 0x7E9CCC8F, Cancel, back 1, Cancel current |

- **Other quit texts:** 0x4cddb0 picks the tournament's ones (0x0A1048AB, 0x5FCA71B2) and
  0x7E9CCC8F "Quit Race?" by mode.
- **NotificationMessage 0x4cd7b0:**
  - a click (0x0C407210) runs the clicked row's handler (+0x44..+0x54).
  - INIT (0x35F8620B) on the current button runs its "Highlight".
  - back (0xB5AF2461) sets the resume flag.
  - the dialog's 0xE1A57D51 sets restart (+0x6d), and 0x7E9CCC8F sets quit (+0x6e).
- **The tick (0xC98356BA):** with a flag set, it first starts "FadeOut" on the Screen group
  0x798C7EFF (0x4ce5f0). Once FadeOut has run, it acts:
  - resume: RCPostMessage(6, 1);
  - restart: (6, 2);
  - quit: 0x4cda50, which sends (6, 3);
  - options: 0x4f6360.

  The "has run" check is 0x4f6c80: the object's current script is FadeOut and its time is within
  the script's length.
- **The GC side:** RaceCoordinator::RCStatePauseCallback 0x800220e0 takes message 6:
  - 1 resumes;
  - 2 restarts (NotifyRestartRace, state 0, message 8);
  - 3 quits (NotifyExitRaceToFrontend, state 0, message 10).

  Message 1 pauses: World::BeginPause, TellPlayersToPause 0x80031f84,
  FEngStartInteraction("MU_Pause.fng").

## The post-race screens (GC; PostRaceResults.fng, PostRaceMenu.fng, MU_PostRaceConfirm.fng)

Ported 2026-11-14 (TASKS.md #63; main.c post_*, racestats.c). All three packages are in
INGAMEB.LZC under their GC names (no _PC variants).

- **The flow:** RaceCoordinator's TheRaceHasFinished 0x800228fc runs SimulateRaceFinish, then
  FEDatabase NotifyTheRaceIsOver 0x800b87ec builds cFinishedRaceStats (Construct 0x800ba72c, one
  FinishedRaceStatsEntry 0x800ba1ec per Race +0x530 order[] entry), then cPostRaceScreenManager
  (ctor 0x800abd40) lists the screens: Results, Style (StyleAnimator.fng, only with style
  points), Rewards (RewardPopup.fng), Menu. The port shows Results and Menu; Style and Rewards
  are logged as not yet.
- **PostRaceResultsScreen SetupRacers 0x800a855c**, one row per finisher (1-4):
  - `Pos%d` "%2d" (DAT_802725ec), `Name%d` "%s";
  - `Rep_%d` hidden outside the career;
  - `CarColor_%d` the GetPartColor of ride part 0x1e;
  - `CarModel_%d` the car model's language hash;
  - unused rows hide their 12 objects;
  - string 0x06E6C46C gets 0x70445B0C (0x4F6B0D68 for drag). The PC package has no such object.
- **SetupRaceTimes 0x800a8f40:**
  - `BestLap_%d` = Timer::PrintToString(best lap, 0);
  - `Time1` = row 1's race time, flags 0;
  - `Lead%d` = the time behind the winner, flags 2 ('+'), or 0x61C9B7A2 when the gap is negative;
  - a finish status other than 1 prints a hash instead: 7 0xB7B75185, 3 0x5D82DBA2,
    6 0x01E66364, 9 0x1CE129E0, 10 0xA7DB717F, anything else 0xD4293449.
- **Timer::PrintToString 0x80193254 / 0x80192dac** (English): "--h:--:--" with hours,
  "--:--.--" with minutes, "   --.--" with seconds, else "    0.--"; flag 4 prints zeros for the
  dashes; IntToString2 0x80192d30 turns leading zeros into spaces; with flags & 3 and more than 9
  minutes (or hours) the text moves one place right and loses its last character, then flag 1
  puts '-' first and flag 2 '+'. Ticks are 4000 a second.
- **Results NotificationMessage 0x800a9d48:** 0xB5AF2461 (A / next) sets advance; the tick
  starts FadeOut on the Screen group 0x798C7EFF and then ChangeToNextScreen. The PC package has
  no Screen group, so the port changes screen at once.
- **PostRaceMenuScreen Setup 0x800a6b40 / Setup(params) 0x800a70c4:** the quick-race table
  DAT_8027243c has 3 buttons: Restart, Statistics (ViewStats, PostRaceStats.fng: below),
  Leave Race. INIT makes Button<count> current (Restart).
  - Back 0x911AB364 sets +0x40: ChangeToPrevScreen (the results).
  - Restart opens MU_PostRaceConfirm.fng with DialogConfig {0xB6583410, 0x639, 0xE1A57D51,
    0x541389E5, 0, 0, 0xB8A7C6CD}; the 0xE1A57D51 reply sets +0x48.
  - Leave Race opens it with {0x79DEE3E5, 0x639, 0x7E9CCC8F, 0x541389E5, 0, 0, 0xB8A7C6CD}; the
    0x7E9CCC8F reply sets +0x44.
  - The tick fades out (+0x58), then DoRestartRace 0x800a7730 (RCPostMessage 8) or DoQuitRace
    0x800a754c (RCPostMessage 10).
- **Not yet:** StyleAnimator.fng, RewardPopup.fng; the AI driving the
  player's car home after the finish (FinishCar's SetInputMode(0)); the leader branch of
  ExtrapolateRaceTime (TimeAroundTrackTable), so a car stopped short gets the elapsed-time
  estimate.
- **Test hook (PORT):** nfsug_config.txt `DebugFinishRace=N` ends each race N seconds after GO
  the way SimulateRaceFinish does; tools/run_azahar_test_quickrace.ps1 -FinishRaceSecs N walks
  every post-race screen. Retail has no such command (FinishRaceJoyHandler 0x8002d228 only skips
  the wait once everyone has finished).

## PostRaceStats.fng (GC; the post-race menu's Statistics)

Ported 2026-11-14 (TASKS.md #63; main.c post_stats_*, racestats.c CalculatePositionsForEachLap).

- **PostRaceStatsScreen ctor 0x800aa230:** the page is the first Player's finish position
  (Player +4 Car, Car +0x1c RacingCar, its +0x0c; 1 with no Player). Init 0x800aa33c finds
  RacerName, RacerCar (not in the PC package), RaceFinishedPosition, AllLapTimesTitle,
  PositionAfterEachLapTitle, LapNumber_/AllLapTimes_/PositionAfterEachLap_1..10, DataName_/Data_1..9
  and TextBack_1..5.
- **Setup 0x800aa5b4(page):** HideLaps, all nine data rows hidden, then for Race +0x530
  order[page - 1]: SetupDrag 0x800aa830 (TheRaceParameters +0x60 or r13-0x7a54), SetupDrift
  0x800aa8f8 (+0x64 or r13-0x7a58) or SetupCircuit 0x800aa99c; mouse_over_L hides on page 1,
  mouse_over_R on the last.
- **SetupCircuit:** RacerName "%s - %s" (the driver's name, the car model's text),
  RaceFinishedPosition "0%d" (the page), rows 1-5, ShowLaps, DrawLapTimes; a lap track (TrackInfo
  +0x74 & 4 clear) adds rows 6-7. Rows, in order:

| Row text (DataName) | Data |
|---|---|
| 0xF9D7F4C2 finish time | PrintToString(race time, 4), 0x61C9B7A2 for none |
| 0xAB44ED8B time behind | the gap to entry 0, flags 2; 0x61C9B7A2 for the leader; a status hash if not completed |
| 0xAE280D3D best lap (lap tracks) | PrintToString(best lap, 0), 0x61C9B7A2 for none |
| 0x5D304669 top speed | entry +0x18 m/s x 2.237 "%3.2f" + 0x8569AB44 (metric x 3.6, 0x8569A25F) |
| 0x5F38E63E average speed | entry +0x1c, the same |
| 0x96DD344F trip odometer | entry +0xac (Car +0x3b4) / 1600 + 0x03458A59 (metric / 1000, 0xBCEA) |
| 0xADBFD917 laps led (lap tracks) | entry +0xa8, "%2d" |

- **DrawLapTimes 0x800aaf80:** for each lap (TheRaceParameters +0x30 laps when the car completed
  the race, else its laps done): LapNumber "%2d", AllLapTimes PrintToString(lap time, 0),
  PositionAfterEachLap "%2d" entry +0x80[lap - 1]. A sprint has one row (the race time) and title
  0x174CC8DC. Rows after the last hide, each with TextBack_<row / 2 + 1>.
- **SetupDrag:** rows 1-5: finish time, time behind, top speed, 0x680AC597 perfect shifts
  "%d/%d" (+0x150 / +0x154), 0x050B14E9 their percentage ("%3.1f" then "%s%%").
- **DrawOnlineReputation 0x800a8104** hides Rep_WonLoss_Data_Title and Rep_WonLoss_Data.
- **NotificationMessage 0x800aa2a8:** 0x911AB364, 0x0C407210 or 0x406415E3 FEngSwitchPackages
  back to PostRaceMenu.fng; 0x9120409E / 0xB5971BF1 Scroll 0x800aa770 (clamped, the left / right
  sound when the page changed).
- **cFinishedRaceStats::CalculatePositionsForEachLap 0x800ba838:** for laps 1..min(laps, 11),
  bList::Sort 0x8016749c (bubble passes) by SortRacingCarByTime 0x800baae4 (a car with no lap
  time weighs 2, the larger running total 1 more), then +0x80[lap - 1] = the place and +0xa8
  counts first places.
- **Not yet:** SetupDrift (no drift scorer); the units setting (0x802f57ed; miles until the
  options have it).

## HUD_SingleRace.fng (GC; the race HUD)

FEngHud ctor 0x800b5dd8 pushes the package; outside a drag race it hides every object, makes the
elements, hides Online_DATA_01 / 02, then SetHudFeatures(0, 0xffffffff) and (0, 0) switch each
element on and off once. Each frame Player::UpdateHud 0x8002f2d8 asks DetermineHudFeatures
0x8002e480 for a 64-bit word (r3 = hi, r4 = lo) and, when it differs from Player +0x4a0 / +0x4a4,
FEngHud::SetHudFeatures 0x800b6560 (lo &= 0xfdfbffff) toggles each element whose bit changed:
HudElement::Toggle 0x800adafc makes each registered object visible when
`(hi & maskHi) | (lo & maskLo)`, else invisible. FEngHud::Update 0x800b63f8 then runs each element.

| Bit (lo unless hi) | Element |
|---|---|
| 0x40 | Tachometer, TurboMeter (drag: the drag tach) |
| 0x200 | RacePosition |
| 0x400 | LapCounter |
| 0x4000 | WrongWIndi |
| 4 | RaceOverMessage |
| 1 | TrackMapWrapper |
| 0x80 | SplitTime |
| 0x1000 | the mirror |
| 0x10000 | SmokeShowGauges |
| 0x20000 | CunningStuntSpread |
| 0x800000 | LeaderBoard (StylePointsGroup runs "Init" / "Leaderboard_Off") |
| 0x20000000 | EngineTempGauge |
| 0x80000000 | DriftGauge |
| hi 0x40000 | NitrousGauge |
| hi 0x20000 | the countdown, 321_Go (PC Speed.exe only; see below) |

DetermineHudFeatures, the parts a single-player quick race reaches: nothing without a car, with a
debug camera (mover types 2..4) or while loading; race stages 1-2 give 0x2000000; stage 3 (the
countdown) 0x2040000 | GetGaugeMode, hi 0x40000; the player finished: 0x40004. Racing: 0x140001,
then the settings' HUD flags (cPlayerSettings +0x40; ResetToDefaults 0x80033b24 gives 0x755) add
0x508 (0x100), 0x80 (4), 0x200 (0x10), 0x400 -> 0x20000 (cleared without Player +0x50),
GetGaugeMode | hi 0x40000 (0x40), the leaderboard with option 0x802f57f1, the mirror with
0x802f57ec; position goes for a goal-2 non-point-to-point race, or one car / free run outside
drift; last 0x4000. GetGaugeMode is 0x40 for DriveCameraMover type 1.

Visibility: FEngSetVisible / FEngSetInvisible reach a group's children, and FEngine::RenderGroup
0x800fd7b0 draws a group's children unless its alpha is 0 or its flag 0x80000000 is set, so a
group's own invisible bit does not hide them.

Elements:
- **Tachometer:** the dial textures from cp_hash("3RDPERSON_") plus the LINES / RED thresholds
  by the engine's max and red-line RPM (DYNTEX); the needle is FEngSetRotationZ (quaternion
  (0, 0, sin(a/2), cos(a/2)), a degrees) of CalcAngleForRPM; speed "%3d" |m/s| x 2.237, units
  "%s" of 0x8569AB44 (mph), gear "%c"; Shift_light hidden by the settings' +3.
- **TurboMeter:** shown only when the engine has a turbo (+0xa8 > 0).
- **RacePosition:** rank "%d", ordinal "%s", "/%d" of the racers not knocked out.
- **LapCounter:** "%2d" laps done + 1, "/%2d" laps; Current: the time since the last start-line
  crossing (the last lap's time for 3 s after a lap; 0x61C9B7A2 before any crossing); Best:
  GetBestLapTime 0x800358a8 PrintToString(.., 4), "--:--:--" only when its seconds are 0 (an
  unset timer, 0x7fffffff from RacingCar::Init, prints as zeros).
- **WrongWIndi:** FadeIn / Blink / FadeOut scripts, text 0x049A8AFC.
- **RaceOverMessage:** "Animate" once; 0xC246A543 for a knocked-out car, else 0x1F98F615.

The port (main.c `hud_*`) draws the package on FEng layer HUD_LAYER over the race on the top
screen (the 640x480 canvas at 0.5, centred) with retail's visibility rules on that layer.

### The track map (TrackMap.cpp)

TrackMapWrapper (bit 1) is only the FEng side: its ctor 0x800b4ce0 looks for TrackMapFinish,
TrackMapStart and track_map_backing, which HUD_SingleRace does not have, and its Update does
nothing. The map itself is a TrackMap that Player::SetHudFeaturesTrackMap 0x8002f178 creates
when lo bit 1 comes on (and deletes when it goes off), placed on track_map_placeholder (in
HUD_SingleRace: FEng (-234, 0), 128 x 128 -> ePoly centre (86, 240), half size 64), and that
Player::RenderTrackMap 0x80031ef8 draws after the package.

- Textures: TRACK%d_MAP (256 x 256, 32-bit, alphaBlend 1, alphaUsage 2) in
  TRACKS/TEX%dTRACK.BIN, which GameFlowLoadingTrackSpecificPart4 0x80049a3c loads with the track;
  CAR_MARKER (16 x 16), CAR_MARKERB (32 x 32), START_LINE (opaque), TRACKMAPFRAME, MAPBACK and
  BKGBMP in INGAMEB.BUN. No mode sets the overlay flag, so TRACKMAPFRAME / MAPBACK are never
  drawn (the ctor only checks they exist).
- The TPK info record (PC) starts 0xc bytes before the name: width +0x44, alphaUsage +0x55,
  alphaBlend +0x56.
- TrackInfo: map x / y offset +0x8c / +0x90 and scale +0x94 (GetCarUVPosition: uv = (pos -
  offset) / scale), angles +0x98 (map rotation), +0x9a (start marker), +0x9c (finish marker).
- Modes (InitTrackMapModeInfo, 0x3c each from 0x8035062c, .bss filled at start-up): rotX, d,
  offset x / y, extra width / height, zoom A / B, zoom-to-target, marker size, start-line w / h,
  rotate / zoomed / markers-rotate flags, alpha +0x34, visible +0x38, overlay +0x39.
  SetTrackMapMode 0x8002e2fc keeps the 1P map byte if it is one of 0x802c5940 (1, 3, 11, 5, 6),
  else mode 1; the option's default (tGlobalDisplaySettings::ResetToDefaults 0x80033cdc) is 0, so
  mode 1: rotX 0xd57a, d 200, offset y -20, extra 37 / 75, zoom 0.564 / 0.2837, markers 0.0959,
  alpha 0.2.
- MapToScreen: rotate by rotX about x, project by d / (z + d) onto the placeholder; vertex alpha
  0x80 where z <= 0, else sat_u8((1 - z / ((halfH + extraH) / 1.5)) x 128). DrawMap scales the
  four alphas by the mode's alpha (mode 1: at most 0x19, ~20% after the shader's x2) and draws
  through ClipPolygon 0x8019fae4 (clip left / top / right / bottom, one fan from the topmost
  vertex) with ePoly mode 0x61 (STQ).

The port: trackmap.c, drawn with model3d_hud_* (hudmap.v.pica).

Mode 5 (in OnePlayerTrackMapModes, but no retail option reaches it): rotX 0xffff, zoom 1 / 1, no
rotation, not zoomed, markers rotate, alpha 0.29, so the whole track, north up. The port's
Options > Display > Track Map "Full Map" (or FullTrackMap=1 in nfsug_config.txt) picks it (PORT; a
UG1 prototype showed the map this way).

Where the modes are picked (the 1-player mode is cPlayerSettings' byte 0x802f57ee; the options'
copy is DAT_8031d058):
- OptionsMenu (front end) DrawTrackMap 0x800e1830 / ScrollTrackMap 0x800e1c70: label 0xD67D2086,
  values 1 0x496817D5, 3 0xEAF13F17, 6 0xCCFA (off); right 1 -> 3 -> 6 -> 1, left the reverse.
- PauseOptionsMenu DrawTrackMap 0x800cd4b4 / ScrollTrackMap 0x800cd7f0: the same cycle (2-player:
  6 <-> 7, 0xEAF13F17 for 7, 0x63C for 11); mode 5 prints "<DEBUG> FULLSCREEN" and is never left.
- The debug page: PauseOptionsMenu DrawTrackMapDebug 0x800ce450 / ToggleTrackMapDebug 0x800ce9ac
  (PC Speed.exe 0x4c0270: "Fullscreen TrackMap", ON 0x63C when the mode is 5, else OFF 0xCCFA)
  sets mode 5 and puts the saved mode back when turned off. SetupDebug 0x800d042c builds that page,
  but PauseOptionsSelectorMenu's ctor 0x800d06b8 hides its "Debug" button and Button_8, so retail
  players never reach it: the full map was cut.

### LeaderBoard (HUD element, lo 0x800000)

Ctor 0x800afa20: +0xf4 / +0x104 / +0x114 / +0x124 hold LBData_%d / LeaderText_%d /
LBTextBacking_%d / LBBacking_%d for rows 1..4 (+0xf0 = 4). LeaderBoardFill and LeaderBoardLine
(+0x134 / +0x138) are not in HUD_SingleRace. +0x13c is the WorldTimer at the last view change.

- SetupLists 0x800b0948: a 0x30-byte slot per race position at +0x20: position, split Timer
  (+8, Race::CalculateSplitTime to the player while the car races, else 0), name (+0xc: the
  profile name for the human, else DriverInfo::GetName), car model name hash (+0x2c).
- SortLists 0x800b0b2c: row 0 is the leader; then, alternating, up to 3 rows from the cars just
  ahead of the player (nearest last), the player, and the cars just behind.
- Update 0x800afc30 (1P): splits for 10 s, then driver names for 2 s (+0x140), splits, car
  names for 2 s (+0x144; +0x148 says which comes next), timed as WorldTimer x 0.00025. Rows past
  the race's car count are hidden.
- DrawTimes 0x800b03e4: the player's row runs "SetPlayerColor" on LBBacking and shows the name;
  the others run "Init" and show PrintToString(split, 2) ("+" behind / "-" ahead), or for a
  finished or out car a language string by its finish reason (7 0xb7b75185, 3 0x5d82dba2, 6
  0x01e66364, 9 0x1ce129e0, 10 0xa7db717f, else 0xd4293449). DrawPlayerNames / DrawCarNames
  0x800b01c4 / 0x800b02d8 show the names or FEngSetLanguageHash(car hash).
- The option's default (tGlobalDisplaySettings::ResetToDefaults: 2) turns it on.
- Race's TimeAroundTrackTable (ctor 0x8003419c, 0x804 bytes: lap time + 256 x {laps/s, start
  time}), built from the racing routes' line for the car class and direction, gives the splits.

### NitrousGauge (HUD element, hi 0x40000)

Ctor 0x800b267c registers nos_lines and nos_fill (neither is in HUD_SingleRace), SR_NOS_Text
(+0x78), NOS_bar_6_1..6 (+0x60), NOS_bar_4_1..4 (+0x50) and NOS_bar_2_1..2 (+0x48), keeps
NOS_bar_6_1's colour as the full-bar colour (+0x44), then Toggle(0, 0).

- Update 0x800b2f54: when the HUD car has nitrous (Car +0x20 is not -0x2a0) and its Timer at
  Car +0x3ec is above 0, SR_NOS_Text and the six-bar stage are shown, else hidden.
  SetStageVisibility 0x800b2858 always hides the four- and two-bar stages. With two players
  and TheRaceParameters +0x64 (or r13-0x7a58) set, every stage is hidden.
- SetStageAvailability 0x800b2914 reads the CarState's Timers: +0x3ac the full charge, +0x3b4
  what is left, +0x3b8 when the burn began, in seconds (x 0.00025). Bars 5 down to 6 - n get the
  full colour, where n = (int)(left / full x 6) is the whole sixths left. The next bar gets that
  colour at alpha (int)(part x 192), part being the share of a sixth left over. The bars below get
  alpha 0. A full charge of 0 changes nothing.
- The port's car has no nitrous yet, so it always reads as having none: the text and the bars
  stay hidden.

### SplitTime (HUD element, lo 0x80)

Ctor 0x800af3cc registers SplitTimeText (+0x20) and SplitTimeLapTime (+0x24, not in
HUD_SingleRace).

- Update 0x800af494: SplitTimeLapTime is always hidden. The split (+0x34) is zeroed each frame.
  On a frame the HUD car completes a lap (+0xd) or reaches a new boundary (+0xe), the player's
  split mode (cPlayerSettings +6, Player +0x26) picks what is shown:
  - 0, ShowRaceLeader 0x800af600: CalculateSplitTime to the leader (order[0]), or to the second
    car (order[1]) when the HUD car leads. Shown when it is not 0.
  - 1, ShowLapRecord 0x800af800: the last lap's time, on a lap.
  - 2, ShowBestLap 0x800af708: the last lap less the race's best lap (+0x18); when that is 0,
    RacingCar +0x84 + laps x 4 less the best lap. On a lap.
  - 3, ShowLastLap 0x800af874: +0x88 + laps x 4 less +0x84 + laps x 4. On a lap, past lap 1.
- On other frames, 3 s (DAT_80272eec) after it zoomed in, both strings are hidden and +0x28 is
  cleared.
- Shown as PrintToString(split, 2). ZoomIn 0x800af908 acts only when +0x28 is clear: it starts the
  3 s (+0x2c), runs "ZoominGreen" (split <= 0) or "ZoominRed" (force), and shows the text.
- cPlayerSettings::ResetToDefaults gives mode 0. CycleSplitTime 0x80033ec8 steps through 0..4,
  and 4 (off) clears HUD flag 4.

### The countdown (PC Speed.exe only, hi 0x20000)

The GameCube build never shows 321_Go: RaceCoordinator::DisplayCountdownNumber 0x80022008 is
empty, and nothing refers to the object. The PC build adds a HUD element for it:

- Ctor 0x4a7f90 (FEngHud ctor 0x4a8e40 makes it at +0x58): maskHi 0x20000 (the PC's
  little-endian +0x14), 321_Go registered (+0x20), Toggle(0, 0).
- SetHudFeatures 0x4a9540 toggles it last, on hi 0x20000. DetermineHudFeatures 0x42e620 ORs hi
  0x20000 into every word it returns, the empty one aside, when the CROWD display option
  (0x700e8c, default 1) is 0. With the crowd on, the countdown is left to the race starter at the
  line.
- Update 0x4a8000 uses the PC's Race::GetCountdownNumberToDisplay 0x434d10, which differs from
  the GameCube's: GO lasts one countdown step, not 1 s.
  - Number 0 hides 321_Go. Otherwise it is shown with "%d", or the language string 0x2b9adc01
    for 4 (GO).
  - The fraction f through the current step comes from 0x434dd0.
  - Alpha is 255 x bSin(0x4000 + f x 0x4000), which is cos(f x 90 degrees).
  - FEngSetScaleX / Y take 1 + 2f, then the position is set back as it was.
- The port draws no crowd and no starter yet, so it counts down as a PC with CROWD 0 does
  (main.c hud_cd_update).

### The HUD on two screens (PORT)

The user asked for a bottom-screen HUD (first like NFSHP2-3DS's; the layout of 2026-11-23 is
theirs). main.c hud_place_objects marks the objects drawn on the bottom screen: the lap block
(LapCounterBacking_1-3; LapNumber, NumberLaps, LapText, CurrentLapTime(+Text),
BestLapTime(+Text)) and StylePointsGroup, with their children. Everything else, the leaderboard
and the split time included, stays on the top screen at retail's places. The bottom screen draws
over the front end's GRITTY_GRAF_BG (draw_menu_bg). With style points (lo 0x20000) the lap block
is at its 640x480 place at 0.5 and the style points' box is put top-right; without them the lap
block spans the width: its backings at one scale (at most 1, at most 64 px tall) widened in x
(g_canvasStretchX) to x 4..316, its text at the same scale centred. Under the band the track
map's placeholder is fitted to the room's height and its view widened to the width
(trackmap_set_wide: the clip, the zoomed quad and the texture box together, so texels and markers
keep their size). The top screen keeps the gauge
cluster, the position and the middle messages.

CunningStuntSpread (lo 0x20000, FEngHud +0x48; main.c hud_sp_update over style.c's moments):
SP_Trick_Point ("%+d" / "%+dx%d" in its colour; "%d" in 0xff800000 when negative or cancelled)
and SP_Trick_Type (the moment's name) for 1 s each (0.5 s with more queued, the continuous ones
last); SP_DATA the race's total, "Highlight" on it and Style_Points_Title when it changes. The
drift objects (SP_Drift_Point, SP_DRIFT_TOTAL ...) stay hidden: no drift races yet.

Not yet: EngineTempGauge, DriftGauge, SmokeShowGauges (their objects stay
hidden); nitrous in the car sim (the gauge reads none); the crowd and the race starter (the HUD
counts down as with CROWD 0); the profile's cPlayerSettings and the options' bytes (the defaults
are used); the units setting (miles).
