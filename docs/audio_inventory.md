# Audio inventory (TASKS.md #28)

Every sound file the PC game ships, and what the port does with it. Checked 2026-11-25 against
`tools/stage.py`, `3DS Files/source` and the GameCube `Speed.elf` symbols.

## Sample banks (`Sound/*.abk` → `SOUND/*.AEM`)

`tools/abk3ds.py` converts each bank into an `.AEM` that `aems.c` runs (the AEMS module image, its
Csis classes and the x86 update graphs lifted to C). `stage.py` stages the folders below.

| Folder | Banks | Port |
| --- | --- | --- |
| `CAR_0..3/ENG_UG_0..3` | `C<class>U<upgrade>_M0_ENG_MB`, `_EXH_MB`, `SHIFTING_SML/MED/LRG_MB`, `Sparkchatter_00/01` | ugengine.c: player and AI engines, shifting, spark chatter |
| `NOS` | `Nitrous_00_MB`, `Nitrous_01_MB` | ugengine.c: EAXNitrous |
| `SKIDS` | `SKID_PAV_MB`, `SKID_PAV2_MB`, `SKIDS_DRIFT_MB`, `SKIDS_DRIFT2_MB` | ugengine.c: skids (drift races use the drift banks) |
| `TURBO` | `TURBO_00..02_MB`, `TURBO_00..02A..D_MB` | ugengine.c: spool and blow-off |
| `IG_GLOBAL` | `ENV_COMMON_MB`, `ENV_CHINA01_MB`, `IMPACT_MB`, `SCRAPE_MB`, `ROADNOISE_00_MB`, `WIND_00_MB`, `WIND_01_MB` | ugengine.c: traffic horns and drive-bys, fountains and bridges, tunnels, impacts, scrapes, road noise, wind (`WIND_00` / `WIND_01` by the engine level) |
| `FE` | `FE_MB` | miniworld.c: the garage's drive-on / drive-off |
| `GLOBAL` | `FE_COMMON_MB` | fesound.c: menu sounds (staged as the raw `.ABK`) |

## Event systems (`Sound/EVT_SYS/*.a1c` / `.csi`)

`COLLISION_EVTS`, `ENGINE_EVTSYS`, `EVTSYS_ENVIRO`, `EVTSYS_FE`, `EVTSYS_TURBO`, `Global_` and
`NFSU_Streams` are the EA event-system scripts (Csis class tables). They are not staged: the
port calls the retail logic directly (EAXTunerCar, EAXCollision, EAXFrontEnd, ...), and the
classes it needs come from each bank's own Csis table in the `.AEM`.

## Streams (`STRMBANK/*.abk` offset tables + `SNDSTREAMS/*.ast` / `SpeechStreams/*.ast`)

| Stream | Size | Retail class | Port |
| --- | --- | --- | --- |
| `STRM_Music_UG0_MB` | 133 MB, 27 songs | EAXS_MusicStream | femusic.c: EA Trax (none in drift / drag races, as retail) |
| `STRM_English_Speech_MB` | 18 MB, 277 lines | EAXS_TCMStream (PlayByChannelID) | fespeech.c: front-end speech (the PC ships English only) |
| `STRM_French/German/Italian/Japanese/Spanish_Speech_MB` | `.abk` only | -- | not shipped by the PC game (no `.ast`) |
| `STRM_AMB_Stereo_MB` | 108 MB, 320 streams | EAXS_AmbStereoStream | ambstream.c: the zone's bed (#97) |
| `STRM_AMB_MonoPoint_MB` | 9 MB, 92 streams | EAXS_AmbMonoStream | ambstream.c: the zone's point source (#97) |
| `STRM_SpecialStream_MB` | 5 MB | EAXS_StreamManager::PlaySpecialStream | ported (#98; the plane #106) |
| `*_PCD.abk` | small | -- | PC demo variants of the music / ambience tables; unused |

### Ambient streams (#97)

Retail plays a stereo ambience bed and mono point sources in races:

- `EAXS_StreamManager::GetCurrentAmbientZone 0x80151bfc` takes the drivable section under the
  player's car (or the view's camera). The section's hundreds become a zone letter ('@' + n / 100)
  and its remainder a sub-zone. A change calls `SetupWorldDataTransitionData` and
  `ReMapAmbientStereoCodes 0x801520c0`.
- ReMapAmbientStereoCodes reads the track's tables at manager +0x274 / +0x278 (+0x27c rows,
  +0x280 columns), `gnMonoPointSectionMap` (39 entries of 5 words: zone << 8 | sub-zone) and
  `gnAmbStereoTransitionMap` (6 rows of 0x28 bytes). It sets the stereo bed (+0x1e0), the mono
  point stream (+0x1f0, +0x1f4) and its 3D-mix distances (`gfAmbMCMinMaxDist`).
- `EAXS_AmbStereoStream` (0x8015474c..0x80155ec8) runs two channels that crossfade. The fade
  speed follows the car's speed (`UpdateStreams 0x801549ac`). It has pre-race, countdown and
  post-race states, plus pause.
- `EAXS_AmbMonoStream` (0x801539c4..0x801546a4) plays one 3D point source.

Ported in `ambstream.c` (2026-11-25); its header comment has the retail details:

- The game mode comes from the track as in `EAXSound::StartingRace 0x80133fac` (1001..1008 ->
  1..8, 1102..1109 -> 0xb..0x12, the drag tracks -> 0x13..0x19, drift -> 0x1a). The mode picks
  the zone table (`gnT####_AmbS_XMap`).
- A stream ID is a channel of the bank (`gnStrmChannelMap_AmbStereo`: 75, 4, 4, 6, 75, then 6
  each for IDs 5..30, the bank's 320; the mono bank has 22 channels of 4). A stream is picked
  at random among the channel's unplayed ones, as speech (`InitializeNextStream 0x80153058`).
- The point sources' places (`gbV3AmbientMonoPointPositions`) are filled by a static
  initializer (0x80158c6c). They were read by emulating it.
- The mono bank's streams are 2-channel too. Some of its records have two parts, the first a
  stub of 1..8 samples; the second part plays after the first.
- Ported since: the pre-race / countdown streams (IDs 0, 4) and the post-race win / loss
  streams (IDs 1, 2; #104). The stream levels come from pnAmbStereoVolumeMaps / pnAmbMonoVolumeMaps, times the mix's
  global channels 2 / 3 (docs/retail_mixer.md). The transition streams (gnAmbStereoTransitionMap: E1 / E2 ->
  28, K2 -> 29, M3 -> 30) are dead in retail: nothing reads the ID ReMapAmbientStereoCodes stores.
  The point source's roll-off is the 3D mixer's (st3DMCTL_MonoPointStreamObj with the zone's pair).

### Special streams (#98)

`ProcessSpecialStreams 0x80151360` plays one-shot streams from `STRM_SpecialStream_MB`:

- In the drag modes (game modes 0x13..0x19, race stage 4): ID 0 (the player's engine blew,
  `Car::IsEngineBlown`, and the car isn't totalled) and ID 1 (the player's car is totalled,
  Car +0x85c), set each frame by `ProcessRace 0x80151594`, once each. The split-screen car's
  variants wait for `GetPlayerMixMode` == 1. ID 3 (the drag train, st3DMCTL_DragTrainSndObj)
  plays once on track 1201, once EAXSound +0x80 is set: TrainSoundObject::Update 0x8014d04c sets it
  while the train is inside its 3D mix's minimum distance (350 m), and ProcessRace latches it.
- In game mode 4 or 0x12, ID 4 (st3DMCTL_PlaneSndObj) plays when EAXSound +0x8c is set:
  `PlaneSoundObject::Update 0x8014ceb4` sets it on track 1004 while the plane is inside its
  minimum distance (`IsInsideMinDistance 0x80145b8c`: under st3DMCTL_PlaneSndObj_0 0x802c2610
  +0x58, 150 m; +0x5c 200 m). `SoundObject::Update 0x8014be5c` moves the object with the
  WorldObject, so it is the flying plane's distance. ProcessSpecialStreams' +0x230 latches as
  it starts and clears when the plane is out of range and the stream has ended, so it can
  play again.
- The bank: 33 records, 3 per ID (`gnSTRMSpecialCase_CHMap 0x802c0b90`); the levels
  `gnSpecialCaseStreamVolumes 0x802c0fd0` (0x7fff for IDs 0, 1, 3; 0x5a81 for the others).

`StopLowerPrioritySpecialStream 0x8015119c` makes room for a new stream when no channel is free.

Ported (#98, ambstream.c): IDs 0, 1 and 3, unplaced, one at a time. The plane (ID 4, #106) within
150 m of worldobj.c's plane, placed at it (pan and st3DMCTL_PlaneSndObj_0's 80..200 m roll-off); it takes the ambience's
point-source slot until it ends (retail has a slot for each).

## Stand-ins in what is ported

These are logged as PORT in the code (TASKS.md #75):

- The Doppler is retail's since 2026-11-28 (mix3d.c mix3d_doppler): GenerateDopplerFactor 0x80145fb0
  gives 343 / (scale x the distance's rate of change + 343), the rate as 1000 x the frame's change
  over its ms (+0x170) and the scale each st3DMCTL record's +0x64 (references at +8; 0 none): AI
  engines 1.2, traffic 0.5, the fountain, plane, collisions and point streams 1.0, the trolley and
  the bridge warning 0 (no shift), the lamppost and wind no reference. PORT: the listener is the
  player's car, and the divide is held at 2 for a source closing at half the speed of sound. Only
  the AI engines (their pitch offset), traffic horns, the trolley and the bridge take it in the port.
  (The 3D mixer's roll-off is retail's since 2026-11-27: mix3d.c, GenerateDistanceRolloff with each
  sound's st3DMCTL_* record; see "The 3D mixer's roll-off" below.)
- The runtime Slopes (Slope::Initialize 0x8014ac68 (y0, y1, x0, x1); GetValue: y0 + (y1 - y0) x
  the clamped (x - x0) / (x1 - x0)) are set by a static init at 0x80158c6c and by
  EAXCollision::UpdateTweaker 0x8014744c:

  | Slope | y0 .. y1 over x0 .. x1 | Port |
  |---|---|---|
  | ShiftingAttackVolSlope | 26000 .. 32767 over 4000 .. 7000 rpm, x SHIFTING_ATTACK_VOL 0x5208 >> 15 | ported (2026-11-28) |
  | SparkChatterFrequentySlope | 2 .. 1 over 2000 .. 8000 rpm (the gap between blips) | ported (2026-11-28) |
  | SparkChatterIntensitySlope | 0 .. 127 over 2000 .. 8000 rpm | retail drops its value |
  | Wall / Car / SmokeImpulseScale | 0 .. 1 over 0 .. 3 (x1 x ImpactSlopeSensitivity[+0x348, GetSurfaceType]: 12, 1, 1, 1, 17, 13, 1, 7) | ported (2026-11-28): car 0 / 1, world 2 / 4, smokeable 7 |
  | WallScrapeScale / SmokeScrapeScale | 0 .. 1 over 0 .. 40 / 5 .. 15 (x0 is ShouldBeginScrape's threshold) | the wall's ported (2026-11-28) with nScrapeVolume 0x36b0; smokeables have no scrape in the port |
  | Reg / DriftYawAngleToSideSkidTable | 0 .. 1 over 0.25 .. 0.4 / 0.31 .. 0.6 (re-set per car class) | ported (2026-11-28) with GenerateSkidNoise |
  | RoadNoiseTransitionVol / Pitch, RoadNoiseSpeedToPitch | 20000 .. 32767 / 3600 .. 4400 over 12 .. 60; 1500 .. 4500 over 0 .. 100 | ported, with GenerateRoadNoise (2026-11-28) |
  | BarrelImpulseScale | 16000 .. 32767 over 15 .. 60 (the car's mph, +0x338) | ported (2026-11-29): the WATER_DRUM roll x it >> 15 (BeginImpact__19stSmokableCollision 0x8014a620, +0x34c bit 4: a car involved) |
  | JumpLandingIntensity | 0.4 .. 1 over 0.4 .. 1 | ported (2026-11-29): EAXTunerCar::BottomOutUpdate 0x8013b828 reads it for the player's landing thump (each front wheel's |susp x / bump-stop max|; wheel 1 takes the rear axle's info), LandJumpPlay 0x8013b3fc at half the sum: IMPACT_WORLD sample 12 at JUMP_LANDING_VOL 0x6784. The bottom-out thump (SFXMessage 5, BottomOutPlay 0x8013b600) beside it: sample bRandom(3) at BOTTOM_OUT_VOL 0x55f0, both refreshed on MIX_CAR_IMPACT |
  | BreakingPitchVsSpeed | 3000 .. 5000 over 30 .. 100 mph | nothing to port: its one reader, EAXTunerCar::BreakingEffectUpdate 0x8013fdac ("SND: Breaking Effect", ShouldDoBreakingEffect 0x8014009c: over 20 mph, a wheel's +0x1bc / +0x1c0 at 0.5 or more), is never called (no call, no vtable entry) |
  | REFL_VELOCITY_ROLLOFF | 0.15 .. 1 over 30 .. 170 | ported with the tunnel wooshes |

  The impact Slopes' x is Collision +0x48 (collworld.c's collImpulseSum, Collision::AddImpulse's
  sum; a smokeable's x its GetMassInverse), and +0x348 is the collision's GetSurfaceType (vtable
  +0xcc: stCarOnCarCollision 0x80149990, stWorldCollision 0x80149d10, stSmokableCollision 7).
  PORT: an impact under an impulse sum of 1.5 starts no sound (wall rubs spam voices).
  EAXTires::GenerateSkidNoise 0x8014374c is ported (2026-11-28, ugengine.c fx_skids): per side
  (right FR RR into EAXSkids +0x160c, left FL RL into +0x1610), the tables indexed [drift][tire
  upgrade level > 1]. Forward: the side's on-ground slip x x gfTireForwardSkidSensitiviy, clamped
  to gfMin / MaxForwardSkid, a 5-sample Average, 0..1024. Squeal: the larger traction use (Wheel
  +0x168) above gfTractionUsageForSqual for gfTimeBeforeSqualBegins, above 0.5 m/s. Side: the
  yaw Slope x (1 - TRACTION_VS_SLIP) x 1024 plus the sideways speed share x the mix x the squeal
  (smooth, giMaxIncrementOnSquals up, 60 down); the side away from the yaw x gfSideSkid_RLBalance.
  Back: slip y (when slip x < 0) x gfTireBackSkidSensitiviy, clamped, averaged, mixed with the
  reversing speed share x the squeal (smooth 30 / 39); both only when max(e-brake, brake) > 0.15.
  Volumes: MASTER_SKID_VOL x SKID_FWD / BCK / SIDE_VOL >> 15, x 0x2d3b on terrains 8, 9, 14, 15, 22.
- EAXTires::GenerateRoadNoise 0x801442a4 is ported (2026-11-28): per side, RoadNoiseVolumeCurve
  at the MPH x (1 + min(|the side's on-ground slip| x 0.01, 0.15)), then the right x 1.1 and the
  left x (1 + min(its mean traction use x 0.1, 0.1)), up to 32000; the pitch RoadNoiseSpeedToPitch
  x (1 + min(|slip| x 0.01, 0.2)) x (1 + min(the mean traction use x 0.15, 0.15)), up to 6000.
  Update__12EAXRoadNoisef takes the bumper view's loops to 8000 / 32768 after the music duck.
- AI engines play only within 100 m, to save voices.
- The car banks are retail's (2026-11-28; LoadInGameSoundBanks 0x80132aa4's queue resolved by
  EAXAemsManager::SetCurrentBankPath 0x80135f98; Speed.exe's tables are the same):
  szAfterMarketBanks [index x 5 + level] gives nitrous_00 at nitrous levels 0..1 and _01 at 2..4,
  SparkChatter_00 / _01 / _01 / _00 at engine levels 0..1 / 2 / 3 / 4, shifting SML / MED / LRG
  at 0 / 1..2 / 3..4; szTurboLoadBanks [letter x 5 + turbo level] TURBO_00 / 00 / 01 / 02 / 02,
  the letter DriverInfo +0x42d (RideInfo +0x425, FECarConfig +0x0c) clamped to 0..3: none, A,
  B, C (the D banks are never loaded); szRoadNoiseBanks' skids by [drift][tire level]. The wind
  (szEnviroBanks) is WIND_00 under engine level 2, else WIND_01. Retail leaves ENV_COMMON and ENV_CHINA01 out of drift races, and so does the port (2026-11-28).
- The mixer (EAXMixMgr, docs/retail_mixer.md) is ported in full: the mix types (7 and speech's 9
  included), the envelopes, and the music's duck / amp. Car channel 5 is unused in retail.
- The drag train (TrainSoundObject 0x8014d04c): ID 3 waits until the nearest train object is within
  350 m (st3DMCTL_DragTrainSndObj +0x58) and is panned at it at its own level (+0x5c, 200 m, is under
  +0x58, so no roll-off is taken from it).

## The 3D mixer's roll-off

Ported 2026-11-27 (mix3d.c). `EAXS_3DMixer::Update3DMix 0x80145944` runs `GenerateDistanceRolloff
0x80145c68` each frame for a placed sound; the result (+0x54, Q15) scales its volume
(+0x50 = +0xa8 x +0x54 >> 15). The mix control (+0xbc) is one of the `st3DMCTL_*` records
(0x802c2100.., 0x6c bytes): +0 the kind (0 none, 1 / 3 the distance projected by the angle's
cos / sin, 2 / 4 plain), +4 the azimuth the quadrant comes from, +0x18[4] each quadrant's curve,
+0x28[4] its mode (all linear in UG1), +0x38[4][2] its near / far distances.
`GenerateQuadrant 0x80145b2c` splits the azimuth (q = azim >> 14); each quadrant's normalised
distance goes through `GetCurveOutput 0x80144cc4` (g_nArrayQ15PowerTable 0x802c123c: curve 0
1 - x, 1 T, 2 / 4 T^2, 3 1 - T(511 - i), 5 T x (1 - T(511 - i)); 0 past 511.5 / 512) and
`GetAzimShapeOutput 0x8014509c` blends this quadrant's and the next one's by the angle.

| Record | Curve | Near / far (m, ahead / right / behind / left) | Used by |
|---|---|---|---|
| AIEngines | 5 | 2/150, 2/120, 2/100, 2/120 (kind 2) | the AI racers' engines |
| TrafficCar | 5 | 10/50 | the traffic horns |
| TrolleySndObj | 5 | 20/160, 20/120, 20/100, 20/120 | the trolley |
| BridgeWarningySndObj | 5 | 25/220, 25/150, 25/140, 25/150 | the bridge bells |
| FountainSndObj | 5 | 20/125, 20/100, 20/85, 20/100 | the fountains |
| PlaneSndObj_0 | 1 | 80/200 | the plane's flyover stream |
| NormalCollisionsObj | 5 | 10/80, 10/30, 10/30, 10/30 | world / car impacts |
| SmokableCollisionObj | 5 | 10/60, 8/35, 10/60, 8/35 | smokeables |
| MonoPointStreamObj | 3 | gfAmbMCMinMaxDist's pair per zone | the ambience's point source |
| Lamppost | -- | kind 0: no roll-off | lampposts |
| Wind | 2 | 1/65 | the wind sources |

Curve types 6..8 (GetDistanceRolloff 0x80144aa4) and the inverse mode aren't used by UG1's records.
