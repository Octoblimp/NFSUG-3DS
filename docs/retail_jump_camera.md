# Retail jump camera (Player zones 6 and 7)

When the player's car leaves the ground fast and high enough, retail slows the world down and cuts to a
camera at the side of the road ahead. Addresses are SpeedPS.elf (GameCube, with symbols). The port is
`3DS Files/source/jumpcam.c`.

## Player zones

Player +0x60 is the current zone (0..7).

- **RequestZone 0x8002d2d0** (player, zone, ...). Its callers:

  | Caller | Zone |
  |---|---|
  | UpdateGameState 0x8003152c | 1 |
  | RacingJoyHandler 0x80032e38 | 3 |
  | CheckForWildCollision 0x8006d940 | 6 (the crash camera: docs/retail_car_damage.md) |
  | FinishMovement__3Carf 0x80024f3c | 6 (the jump), 7 (twice) |

- **Gates.** RequestZone refuses all of these:
  - a drift race (TheRaceParameters +0x64 = 0x802f5734, or r13-0x7a58);
  - a smokeshow (+0x68 = 0x802f5738, or r13-0x7a5c);
  - a NIS playing;
  - game state 9;
  - the race coordinator (r13-0x7a50) anything but Racing (4);
  - a zone over 7;
  - two players, or another player already in a zone (GameStatePlayerZoneTable).
- **The slider gates.**
  - Zones 6 and 7 need DAT_802f57f2 (TheRaceParameters +0x122), the Jump Cameras slider byte. It is
    0..255, in steps of 64 from ScrollJumpCamera 0x800cc84c. 0 turns the jump cameras off.
  - Zones 1–5 need +0x123, which only HandlePauseMenuReplaySpecialEvents sets.
- **Zone 6.** World::SetTimeScale(0.4, 8 s, PlayerClearZone), then ChangeCameraMover(0xf) unless in a
  replay or demo.
- **Zone 7.** The same time scale, then ChangeCameraMover(0x10).
- **The end of RequestZone.** RadialBlurOn; +0x60 = zone, +0x250 = 1.
- **ClearZone 0x8002d82c** does these in order:
  - RadialBlurOff;
  - for zones 1–2 and 6–7, RestoreCameraMover, and a car in DampeningMode 1 (Car +0x38 == 1,
    after a wild collision) that is not totalled gets SetDamageToZero;
  - ResetTimeScale; +100 = the old zone; +0x60 = 0;
  - ClearZoneSound (when asked); DetermineInputMode.

## The time scale (World::GetTimestep 0x8001eddc)

- The timestep is the real dt × World +0x2e0 (the scale).
- +0x2e4 counts down in **real** time. At 0 the scale goes back to 1, and the callback
  (PlayerClearZone 0x8002d2ac, which is ClearZone(1)) runs.
- ResetTimeScale 0x8001ece0 sets the scale to 1 and clears the rest.

## FinishMovement's checks

- **Every frame:** in zone 6 or 7, a wheel down ends the zone (ClearZone(1)). A car in DampeningMode 1
  (Car +0x38 == 1, after a wild collision) instead needs all four wheels down and 0.5 s past Car
  +0x4a8 (SetDampenMode(1)'s time, for a human's car).
- **Every 8th frame** ((frame + 3) & 7 == 0), with no zone 6 or 7, all of these:
  - no wheel down (Car +0x3c8 == 0);
  - Player +0x48c == 0;
  - the speed (+0x3d0) over gJumpSpeedMaximums.

  Then AverageAir(gAirtimeMaximums, &height, &air, 1) runs, and Car +0x4a4 (the switch time) is set to
  now + air × 0.5 when air ≥ 0.9, else now + 5. When the height is over gJumpHeightMaximums, the air is
  over gJumpAirtimeMaximums, and IsJumpCamAvailable passes, RequestZone(6) runs.
- **In zone 6:** while the car comes down (vz < 0), zone 7's eye height (+0x584) is raised to the car's.
  Once the time passes +0x4a4 (a car in DampeningMode 1: 3 s past +0x4a8), ClearZone(0) and then
  RequestZone(7) run.

## The graphs

The static init at 0x8003af2c builds them, each 2 points with x the slider value:

| Graph | r13 | Slider 0 | Slider 255 |
|---|---|---|---|
| gJumpSpeedMaximums (m/s) | -0x5a24 | 50 | 5 |
| gAirtimeMaximums (the horizon, s) | -0x5a1c | 4 | 0.5 |
| gJumpHeightMaximums (m) | -0x5a34 | 2.5 | 0.5 |
| gJumpAirtimeMaximums (s) | -0x5a2c | 2.5 | 0.5 |

GetValue 0x8018fd78 interpolates linearly and clamps at the ends.

## AverageAir 0x80028f70 (T, &maxHeight, &airTime, stopAtGround)

- **The start** is the average of the four wheels' bottoms. Its height over the ground is
  h0 = max(0, z − GetElevation).
- **The path.** It runs n = speed × T / 3 steps, at t = T × i / n. The position is p0 + v·t + ½·a·t², with
  a = −(0.3 × speed × (CarPhysicsInfo +0x264 + +0x268) / +0x110 + 9.8).
- **The air time.** When h0 > 0, the clock starts at **T × n** (`fmuls f30, f24, f0` at 0x800291c8: the
  horizon times the step count), and the air time starts there too.
  - FinishMovement only asks with no wheel down, so in practice the air-time test always passes and the
    switch time lies far ahead. The height decides, and zone 6 runs until the landing or the 8 s.
- **The result.** It returns the most height and the latest airborne time. With stopAtGround set, it
  stops at the first step that meets the ground.

## IsJumpCamAvailable 0x8002b8f4

- **Excluded spots.** The jump cameras are off within 40 m of (1415, −920) on track 1001 and of
  (1290.9, −905) on track 1002.
- **The road ahead.** The car's FuturePoints need a run from the closest point to the first point at
  least 75 m on (DAT_8026a768), with 5 or more points. The run is stored (+0x5c4 / +0x5c8) with a copy
  of the points (+0x5c0, which CleanUpJumpCam frees).

## The cameras (ChangeCameraMover 0x8002bce8)

**0xf, the zone 6 shot.** A TrackCarCameraMover looking at the car:

- The point is the run's end (+0x5c8), less 2 when the run (+0x5c8 − +0x5c4) is over 4 points. Its
  two road edges, 2 m past them (GetMinL − 2, GetMaxL + 2), are the candidates. The eye is the one
  less far ahead along the car's velocity; +0x88 is −0.4 on the min-L side, +0.4 on the max-L side.
- Zone 7's place (+0x57c) is the run's start plus 2, on the other edge.
- **LineSegmentIsInBounds 0x8005a4a8** (car, eye, the points from the start to the eye's point less
  one): each point's road section (GetMinL .. GetMaxL) must cross the segment from the car to the
  eye (LineSegmentsIntersect). If one doesn't (the view leaves the road), both places take the
  other side and +0x88 flips.
- Both are raised 1 m, and the eye is kept at least 1 m over the ground.

**The CameraDataItems** (Player +0x558) that TrackCarCameraMover 0x80092a7c / Update 0x80092fb8 read:

| Item | Value | What Update does with it |
|---|---|---|
| +0x50 / +0x54 | 2, Player +0x55c | the eye spline: both points are the eye (+0x55c = +0x56c), so the eye stays put |
| +0x3c | Player +0x5bc, 32 × (g_InitJumpZoom 20, 0, 0) | the zoom spline; +0x08 is 0, so it is the FOV in degrees: **20°** |
| +0x0c / +0x10 | the car's speed, a TrackPathCoordinate field | the zoom spline's place, by the speed between them |
| +0x84 | 0.2 | the look raised by 0.2 × distance × tan(FOV / 2) |
| +0x88 | ±0.4 | the look moved across by ±0.4 × distance × tan(FOV / 2), along (eye − car) × up |
| +0x5c / +0x60, +0x64.., +0x78.. | 0 | no spring, no car-space offset |
| +0x58 | Player +0x58c (zeros) | no bank |
| +0x30 / +0x34 | 0.5, 10000 | Camera +0xbc / +0xc0 |

So the shot is a 20° telephoto from the roadside spot, the car a little off the frame's centre.

**0x10, the zone 7 shot.** The eye moves to +0x57c, with its height kept at least the car's and 1 m
over the ground. +0x88 changes sign. The zoom spline's points are 20 − 0.25 × i (g_JumpZoomAdj
0.25, i = 0..31): the shot narrows toward 12.25° with the car's speed (PORT: held at 20°; the
spline's place needs +0x10's TrackPathCoordinate field).

## Sound

MixUpdate 0x801427f4 sets mix type 7 (SetMixType(7, −1)) while Player +0x60 is 6 or 7, and otherwise
ends it.

## The port

- **jumpcam.c** has:
  - the zone state machine, the graphs and AverageAir;
  - the time scale, with the 8 s in real time;
  - the two camera places.
- **Elsewhere:**
  - racescene.c scales the frame's dt by it and uses its eye and look in place of the chase camera's.
  - ugengine.c sets and ends mix type 7.
  - main.c passes the Options slider, `g_optJumpCam`, and has the test hook `DebugJumpCam=`.
- **PORT differences:**
  - The player's FuturePoints (futurepoints.c, the AI's) are built from its driving location at each
    check, with a 150 m reach. The signpost decisions are RealController::WantToTakeSignpost
    0x801afb9c (type 8 or 2) under CarController::SignPostDecision 0x8005bbe0 (the car's
    direction, not type 3), without the sticky decisions.
  - Where retail's spot 2 m past the edge has no ground within 1 m over the eye (it lies in a
    cutting's wall, as on the track 1006 shortcut), the camera takes the road's middle at that
    point. Retail lifts it onto the ground above, where the wall hides the car; a spot just inside
    the edge still had the kerb's bollards and planters in the way (Azahar).
  - Zone 7's zoom is held at 20° (retail narrows it toward 12.25° with the speed).
  - The start is the car's position less its rest height.
  - Not ported: the radial blur, ClearZoneSound and Player +0x48c. For a car in DampeningMode 1, +0x4a8 is taken as the zone's start (the crash camera asks for zone 6 at the hit).
