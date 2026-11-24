# Retail AI racers (TASKS.md #62)

How UG1's AI opponents drive, from the GameCube debug build (`Gamecube Files/Speed.elf`). Also
what the port has of it in `3DS Files/source/` (aiutil, drivetarget, futurepoints, psychodriver,
aidriver). Every ported function cites its retail address in the source. `PORT` marks code with
no retail counterpart. `NFSUG-3DS:` marks deliberate changes. Steps not ported say "not yet".

Traffic cars are covered in `docs/retail_traffic.md`: the TrafficTeleporter, the TrafficMover and
the racescene wiring (`traffic.c`). The TrafficController they drive with is aidriver.c's
`ai_traffic_*`.

## 1. The chain

Each frame, `World::DoTimestep` runs every car's controller think, then its driver's Drive, then
the movers. For an AI racer (DriverInfo type 2, Car +0x24 == 3):

```
AIDriver::Think 0x800682bc                       (AIDriver : AICarController : CarController)
  AICarController::Think 0x8004b304              one AI racer per frame (frame % 8), >= 0.2 s apart
    DrivingInformation::Update 0x8004deb4        where am I: DrivingLocation + FuturePoints
    AIAction::UpdateStatus / InterruptAction     keep, replace or interrupt the current action
    AIGoalWinRoadRace::ChooseNewAction 0x8004e858
    <action>::CalculatePointsToDrive             DrivingChoice::BuildDriveTarget -> a DriveTarget
    ExecuteCurrentAction 0x8004d070              PsychoDriver::SetTarget + SetDesiredSpeed
PsychoDriver::Drive 0x80063b50                   every frame: steer at the DriveTarget (PID on
                                                 heading error), throttle/brake/gear to hold the
                                                 desired speed
Car::Move -> PhysicsMover                        the same physics as the player's car
```

**PsychoDriver vs RealDriver.** Both derive from `CarDriver`. They fill the same Car control
fields: steer (+0x1ac, 65536 to the turn), gear (+0x1b0), throttle (+0x1b8), e-brake (+0x1bc)
and brake (+0x1c0). `Car::Move` reads those fields the same way whichever driver filled them.

- **RealDriver** maps the pad through PlayerSteering (speed-sensitive max lock and steering rate)
  and the transmission / start-line logic. It is carsim's `drive()`.
- **PsychoDriver** is the AI's driver. It computes a wheel angle directly from PID loops on the
  heading error to a point on its DriveTarget (no PlayerSteering filtering). It also picks its
  own gear.

So an AI car runs carsim's `move()` without `drive()`. That is `ai_move_physics`.

## 2. Wiring (per frame, for each AI car)

Wired in racescene.c (opponents_ai_init, opponents_step, opponent_reset) since 2026-11-14. The
frame step must never be 0: PidError::Record divides by dt, and 0 / 0 stays in the derivative
Averages (a millisecond frame clock can step 0; opponents_step skips it). Azahar run 29 on 1003:
three AI cars, all launched at the GO and followed route 39 -> 35 at up to 102 mph. Each AI car
has its own CarCollisionBody and CollWorld: racescene calls coll_car_world_step with a NULL
input in place of ai_move_physics (no RealDriver; run 31: a 114 mph wall hit, 9 contacts, the
car drove on). Not yet: car-vs-car (each CollWorld has one dynamic body).

The cars see each other through retail's Avoidables. Each AI car's `ai_init` registers its own
`AiAvoidable` with the world. racescene registers the player's first (`ai_avoidable_init` with
`AI_DRIVER_HUMAN`, its collision body's box) and gives each AI car its body's box
(`ai_set_bounding_box`). Every frame, before the cars step, `ai_avoidables_update` refreshes each
one's predicted DriveTarget.

```c
ai_world_tick(&world, dt);                    // once: tick += dt x 4000, frame++
ai_avoidables_update(&world);                 // once: AvoidableUpdate (World::DoTimestep)
for each AI car:
    ai->closestPlayer = <metres to the human>;  // World::GetDistanceToClosestPlayer
    ai_step(ai, dt);                          // Think + PsychoDriver::Drive + controls into CarSim
    ai_move_physics(ai->car, probe, user, dt);  // physics without RealDriver (or collworld's step)
    if (ai->car->resetRequest) { <ResetToRoutePoint onto ai->loc.point>; ai_just_reset(ai); }
```

- `ai_step` runs before the AI car's physics step. It replaces the `carsim_update` call for
  opponents.
- `tr_location_think` is the human player's controller (TrackRouteLocation). The AI does not use
  it: it keeps its own `DrivingLocation` in `AiCar.loc`. Order relative to it does not matter.
  Run the AI think in the same "controllers" phase, before any car moves.
- **Countdown:**
  - set `world.canStart = false`, `ai_set_start_line(ai, true)` and carsim race state 2;
  - at the GO, set `world.canStart = true`, `world.raceStartTick = world.tick`,
    `ai_set_start_line(ai, false)` and race state 4.
- **Finish:** `ai_finish(ai)` when the car crosses the line (see §5).
- `world.difficulty` points at GLOBALB chunk 0x34B00 (TheDifficultyInfo 0x8030740c). `skill` is
  the opponent's DecideAISkillLevel result (0..9).

## 3. Ported (with addresses)

### aidriver.c

| Retail | Address | Notes |
|---|---|---|
| AIDriver::AIDriver | 0x80067f78 | PsychoDriver; SetFrictionBoost(1) is a no-op in carsim |
| AIDriver::Think | 0x800682bc | the unstuck progress Average(5) every 1.5 s, then the controller |
| AIDriver::ChooseNewAction | 0x80068374 | JustDrive 7, GetUnstuck 10, AccidentRecovery 14, EndOfRace 0x11, Draft 4 |
| AIDriver::ShouldWeAvoidThisAvoidable | 0x80068524 | difficulty +0x38c per skill row against World::Random; a "no" holds 1 s |
| AIDriver::WantToTakeSignpost | 0x800686c0 | difficulty odds +0x380/+0x384/+0x388 per skill row (0x54) |
| AIDriver::DealWithTakingFutureSignpost | 0x80068954 | |
| AIDriver::JustCrossedSignpost | 0x80068974 | the 2.5 s line-speed holiday (+0x47c) |
| AIDriver::AllowedToCallGetUnstuckAction | 0x80068a20 | 6 s apart |
| AIDriver::GetMinLifetimeForGetUnstuck | 0x80068a7c | 1.3 / 1.6 s |
| AIDriver::GetLookaheadTime / KeepFuturePointsBehindMe | 0x800681cc / 0x80069940 | 3 s, true |
| AICarController::Think | 0x8004b304 | road-race path; the stuck Average(10) and PleaseResetMeLater; between thinks, Block re-runs its points every frame and a side-of-the-player choice is rebuilt |
| AICarController::CleanUpAfterThink | 0x8004d680 | the nearby list's reset (the debug renderers: not ported) |
| AICarController::JustReset | 0x8004ad20 | |
| AICarController::FindClosestTrackRoute | 0x8004ae0c | |
| AICarController::FindWhereIAm | 0x8004cd14 | routes 0..99 (GetRouteNumbersToUse 0x80068634) |
| AICarController::GetAmountOutOfBounds | 0x8004ac80 | |
| AICarController::InterruptAction | 0x8004c3a4 | |
| AICarController::GeneratePointsToFulfillAction | 0x8004c2ac | |
| AICarController::ExecuteCurrentAction | 0x8004d070 | line speed (byte, m/s) x difficulty +0x394; random point offset (+0x3d0, refresh +0x820) |
| AICarController::StopDriving | 0x8004d720 | |
| CarController::SignPostDecision / Sticky* | 0x8005bbe0, 0x8005bd4c, 0x8005be08, 0x8005be50 | |
| CarController::CalculateLookaheadDistance | 0x8005bb8c | max(speed x 3, 50) |
| Race::GracePeriodIsActive | 0x80037754 | 12 s (car numbers 101..149 less) |
| DrivingInformation::Update / Clear | 0x8004deb4 / 0x8004dd94 | |
| DrivingChoice::SetChoice / IsValid / IsEqualTo / BuildDriveTarget | 0x8005ee10 / 0x8005ee80 / 0x8005ef88 / 0x8005f038 | the location and both sides of an avoidable |
| DrivingChoice::FillUpDriveTarget / ReduceCurrentL / GetLateralSpeed | 0x800606ec / 0x80060b70 / 0x800609a0 | |
| DrivingChoice::BuildDriveTargetAroundAvoidable | 0x80060c74 | DecideLateralDistance 0x800612a4, MakeDriveTargetParallelToAvoidable 0x80060f38 |
| DrivingChoice::FixupAvoidableToExcludeFromCollisionPrediction | 0x800602bc | |
| DrivingChoice::IsDriveable / TryToDriveAroundAvoidable | 0x8005f258 / 0x8005fd20 | |
| DrivingChoice::GetPreferredSideOfAvoidable / IsEnoughRoom, AreEqual | 0x80060448 / 0x8005fc00, 0x800614d0 | |
| CollisionPredictor::WhoWillThisDriveTargetHit / WillIHitThisAvoidable | 0x8005a5e0 / 0x8005a7ac | MakeOBBsForDriveTarget 0x8005b2f8, TimeIntervalForSeparatingAxis 0x8005b5d4, IntervalOverlap 0x8005b508 |
| DriveTarget::EstimateScore | 0x8005d490 | CalculateMaxSpeed 0x8005db80 / 0x8005dc48 (Core 0x8005dd74), CalculateTime 0x8005df8c, Fill / BlendWithCurrentAcceleration 0x8005dff8 / 0x8005e3e4 |
| Avoidable::Avoidable / Update, AvoidableUpdate | 0x80182484 / 0x80182590, 0x80182438 | StraightLinePredict 0x80059d74 / 0x80059e0c for the player |
| Avoidable::GetForwardAcceleration / CalculateLookaheadDistance | 0x80182704 / 0x801829ac | |
| NearbyAvoidableList::Build | 0x80182ba8 | every registered car within the lookahead (or catchable) and 3 lookaheads of track; sorted farthest ahead first |
| NearbyAvoidable::GetL, GetRelativeD / L, GetNearbyAvoidable, GetAvoidableAhead | 0x80182b28, 0x8018337c / 0x8018339c, 0x8018363c, 0x80183714 | |
| CanICatchThisAvoidable / DoWeCareAboutThisAvoidable | 0x800598ec / 0x800596a0 | |
| AIAction ctor, AIPlan::SetTimeout, UpdateStatus | 0x8004f2d8, 0x80062400, 0x800508c0 | |
| GetHeadingClassification | 0x8004fa24 | |
| AIActionJustDrive | 0x80051484..0x80051794 | |
| AIActionPass | 0x80051bd8..0x80052384 | score 200; re-aims when the lead changes; done 3 s on with the car 10 m behind; MaybeUseNitrous when driving around a car within 5 m/s |
| AIAction::MaybeUseNitrous | 0x80050834 | +0x1dc for an AI racer (DriverInfo +4 == 2) not burning whose controller can use it (JustDrive every think, Pass, DriveTrafficLane) |
| AIDriver::CanUseNitrousRightNow | 0x80068b10 | see "Nitrous" below |
| AIDriver::CanDisengageNitrousRightNow | 0x80069008 | drag, or the burn past difficulty +0x3bc |
| AIDriver::JustStartedNitrous / JustStoppedNitrous | 0x80069928 / 0x80069934 | +0x4c8 / +0x4cc = now |
| AICarController::ShortTermCanUseNitrousRightNow | 0x8004d91c | 4 wheels down, no wall Collision, drive wheels gripping, gear >= threshold, not about to shift |
| AICarController::IsCloseToShiftingGears / AreDriveWheelsSlipping | 0x8004da68 / 0x8004db54 | RPM outside [down, down + 95% to up]; mean drive-wheel slip > 2 |
| AIActionBlock | 0x800525c0..0x80052bd4 | score from difficulty +0x6c8 (personality row); the car behind arriving within 2 s (a player: 30 s, or within 35 m) |
| AIActionDraft | 0x800518c8..0x80051abc | score 100, Pass's fallback when its car is gone; follows at its speed less (20 - gap) |
| AIActionGetUnstuck | 0x800532f4..0x80053d8c | reverse at -15 m/s toward the point 3 ahead |
| AIActionAccidentRecovery | 0x80054350..0x800546e4 | asks for a reset after 5 s on its side |
| AIActionEndOfRace | 0x80055e08..0x80055fb4 | |
| AIGoalWinRoadRace::ChooseNewAction | 0x8004e858 | GetUnstuck, AccidentRecovery, Block, Pass, default JustDrive |
| AIGoalWinRoadRace::ThrowOutDriveTargetEveryThink / GetSpeedLimit | 0x80062f24 / 0x80062f18 | true / 1e9 |
| Timer::CountDown | 0x801933b4 | 4000 ticks per second |

### The modules under it

- **psychodriver.c:** PsychoDriver::Drive 0x80063b50, CalcSteerToPoint 0x800648cc,
  GetSteeringError 0x8006379c, CalcThrottleAndBrake 0x80064a18, GetMovementIndex 0x80063a4c,
  RecordWheelSlip 0x80063ab0, TractionControlAllowed 0x80064f38, SetDesiredSpeed 0x80063590,
  SetTarget 0x80064874, the start-line state 0x800698bc / 0x800698c8, and the steering /
  throttle memory resets 0x800638a8..0x80063a14.
- **drivetarget.c:** DriveTarget 0x8005bf50..0x8005e9f0 (InterpolatePoint, GetLateralOffset,
  GetPoint, Resample, AddPoint, ShiftLeft, SetPoint, RecalculateLength, IsPointAheadOfCar).
- **futurepoints.c:** FuturePoints 0x801bc72c..0x801c0b40 (Update, BuildArray, FillUpArray,
  AdvancePoint with signpost decisions, the driving-line fixups, FillInFuturePointMinAndMaxL,
  GetDL / GetClosestPoint, CalculateCurvature (both overloads), WhichSignpostWasTaken), with forwards and
  backwards in one struct.
- **aiutil.c:** Table, Graph, Average, PidError, bATan, RadianWrap.

### Nitrous

An AI racer's burn starts in ExecuteCurrentAction 0x8004d070 when its action's +0x1dc is set
(JustStartedNitrous when not yet burning, then CarState::StartNitrous). AICarController::Think
stops it (StopNitrous, JustStoppedNitrous) when it may let go (CanDisengage) and can no longer
use it: between thinks by the short-term test (0x8004bbf0), in the think by the full one
(0x8004bf04). CanUseNitrousRightNow, outside drag races (they go straight to the short-term test):

- **Last lap:** RacingCar +0x09 == laps - 1. Late in it: past 75% of the lap from the start
  line (ComparePercentDistances of Car +0x7e8 x 100 and Race +0x550[+0x54e], + 100 below 0).
- **The last second (difficulty +0x3d2, set for skills 5 to 7):** Car +0x3f4 / +0x3f8 are
  CarState +0x3b4 / +0x3b8, the charge left and the burn's start. What is left after this burn
  at most 1 s, and not late: no. Those skills keep a second for the end of the last lap.
- **Longest burn:** burning for difficulty +0x3c0 (1 s) since +0x4c8: no.
- **Between burns:** not burning and under +0x3b4 since +0x4cc, +0x3b8 on the last lap, 0 late
  in it: no. +0x4c8 / +0x4cc start at 0 (the ctor) and the WorldTimer at 0 at ResetWorldTime,
  so the first burn comes one wait into the load. CanDisengage's shortest burn is +0x3bc.

| Skill | +0x3b4 wait | +0x3b8 last lap | +0x3bc shortest | +0x3c0 longest | +0x3d2 |
|---|---|---|---|---|---|
| 0..2 | 35 s | 17 s | 0.7 s | 1 s | 0 |
| 3 | 30 s | 15 s | 0.5 s | 1 s | 0 |
| 4 | 35 s | 13 s | 0.5 s | 1 s | 0 |
| 5..7 | 30 s | 15 s | 0.5 s | 1 s | 1 |

(GLOBALB chunk 0x34B00, rows of 0x54.)
- **Somewhere to use it:** in a forwards traffic lane, or under 80% of the line's speed
  (GetLineSpeed 0x801aea54), or the line speeds ahead from the car's own FuturePoint rising
  (AreDrivingLineSpeedsIncreasingMonotonically 0x801bece8) for over 1 s (+0x4d0).
- Then ShortTermCanUseNitrousRightNow: the threshold gear is
  AICarControllerGearThresholdForUsingNitrousInCircuitRace (0x803c0dc0, 2 = first), a drag
  race's difficulty +0x3d1 + 1.

PsychoDriver::Drive (0x8006458c) holds the throttle at +0x1d4 with the brake off from a burn
on (+0x208) while the desired speed is not falling.

## 4. Not yet (and where it would plug in)

| What | Call site |
|---|---|
| AvoidAvoidable (MakeNewChoice / TryChoice; the impact-time ShouldWeAvoid) | `goal_choose_new_action`, `action_points` (EndOfRace) |
| IJustGotHit (400): needs per-car collision records from collworld | `goal_choose_new_action` |
| AvoidCrossTraffic, PullOver (9): traffic | `goal_choose_new_action`; PullOver falls back to JustDrive in `choose_new_action` |
| JustDrive's IsDriveable retry onto the line | `action_points` (JustDrive) |
| PickRouteToAvoidAnimation / CanThisCarBeatThisAnimation (type-9 signposts) | `want_to_take_signpost`, `goal_choose_new_action` |
| MadeDecisionToChaseTargetCar | `want_to_take_signpost` |
| Nitrous: PsychoDriver's engine-heat StopNitrous (drag) | `calc_throttle_and_brake` |
| DecideBoostFactor 0x8004c534 (catch-up rubber band; `boost` stays 1) | `execute_current_action` |
| Collision classifications (GetUnstuck's collision tests, PsychoDriver collTimer) | `get_unstuck_score` / `_accomplished` / `_failed` |
| FindResetZone / MaybeResetToTrackPathZone | `controller_think` |
| Movement modes, the BeltMover, timers +0x424/+0x43c/+0x440/+0x428 | `controller_think` |
| Out-of-bounds handling, controller vtable +0xdc | `di_update` |
| Drag races, the human's controller path | `controller_think`, `get_lateral_speed` (movement 0 graph) || FuturePoints aggregate data (FillInAggregateData 0x801bca88) | futurepoints.c |
| Skill tuning beyond the DifficultyInfo reads (personality, per-opponent rows) | `ai_init` callers |

## 5. Deliberate differences and unverified mappings

- **NFSUG-3DS:**
  - `ai_finish` forces EndOfRace and stops the stuck sampling. Retail creates EndOfRace only on
    the replay path; its finished AI keeps JustDrive.
  - PullOver becomes JustDrive.
  - SignPostDecision with all 8 sticky slots full doesn't store the decision. Retail writes
    entry -1.
  - The GetUnstuck goal point is clamped to the route's last point.
  - FillUpDriveTarget returns when "me" is invalid.
  - CanUseNitrousRightNow without the car's own NearbyAvoidable starts the rising-speeds test at
    point 0, and with no driving line (-1) reads no line speed and nothing rising (retail reads
    outside its arrays).
  - IsCloseToShiftingGears on the MellowMover (Car +0x28 == 3) uses the DriveTrain's shift RPMs:
    the MellowMover is not ported.
- **PORT:**
  - The progress rate behind the stuck averages (TrackPathManager length x |RacingCar +0x18|) is
    the track distance covered per 1.5 s, in m/s.
  - `halfWidth` (CalculateMyHalfSizeL 0x80183758) is half the box's width. The box is the
    collision body's (`ai_set_bounding_box`); without one, the wheels' footprint + 0.1 m a side.
  - The AvoidableList is an array of up to 16 in the world (retail: a linked list); each AiCar
    holds its own Avoidable.
  - The car type is fixed at 3 (AI racer); the personality (Block's row) is 0 unless set.
  - The caller sets what the nitrous reads off the race and the collisions: `lapsDone` (RacingCar
    +0x09), `wallContact` (coll_world_car_touches_wall: the car's Collisions' IsWallInvolved), and
    the world's `drag`, `laps` and `startPercent`.
- **Retail quirk kept:** AIActionPass::CalculateScore passes the car's along-road speed less this
  car's (NearbyAvoidable +0x4, `lfs f2, 4(r31)` at 0x80051d14) to CanICatchThisAvoidable, which
  wants a closing speed. A slower car ahead is caught only by the acceleration term or from close
  up, so Pass fires mostly alongside or right behind a car.
- **Unverified:**
  - PsychoDriver vtable +0xbc in JustReset is taken as ZeroSteeringMemory. The vtable symbol is
    absent.
  - The TrackRoute word read by DrivingChoice::IsValid (+0x34 + line x 0x34). It reads `01 00 00
    00` on PC data, so either byte order says "present". It only matters for a nonzero choice
    offset, which nothing sets yet.

## 6. Host test (`tools/src/ai_test.c`)

The test sets up:
- a stock GLOBALB car per grid slot, on TRACKB topology;
- the routes and signposts from trackroute.c;
- TheDifficultyInfo from GLOBALB.

It runs a 3 s countdown, the GO, and N seconds of racing. It reports route point, speed, track
progress, lateral error from the DriveTarget, the action, resets, off-road episodes (probe
misses), stalls and NaNs, and prints every action change with the nearest car. The test has no
walls and no car-to-car collision (cars drive through each other). Off the topology its probe
continues the current route point's plane.

Scenario 1 (10th argument) puts cars 0 and 1 side by side at the first grid marker and car 2
`gap` m behind car 0. Cars 0 and 1 are throttle-capped at `frontThrottle`, a test handicap, so
car 2 can catch up. Example: `ai_test "PC Files" 1001 30 3 0 2 5 -1 "" 1 80`.

| Run | Result |
|---|---|
| 1001 forward, 4 x GOLF (class 3), skill 5, 120 s | all lap (4263..4659 m), 85..93 mph average, 0 stalls / resets / NaN |
| 1001 forward, 4 x SKYLINE (class 2), 240 s | 2 laps; brakes where the line speed drops; EndOfRace stops the finishers |
| 1001 reverse, 8 cars, 150 s | all 8 finish a lap |
| 1002 / 1003 / 1004 forward, 4 cars, 150 s | all finish a lap; on 1004 each car needed one reset |
| 1001 forward, scenario 1, gap 80 m, cap 0.8, 30 s | cars 0 and 1 Block car 2 as it closes (14.2 / 15.7 s), then Pass each other side by side; car 2 never Passes (the quirk in section 5) |
| 1001 forward, 3 cars on the grid, 40 s | Pass 3, Block 1 among them; no stalls / NaN |

What the cars do:
- **Launch:** they rev in neutral on the start line, then launch at the GO.
- **Driving:** they follow the class line (lateral error usually under 1 m), take signposts by
  the difficulty odds, and brake when the line speed falls below their speed.
- **Recovery:** GetUnstuck reverses them back onto the road; the stuck sampler asks for resets.

Fast bends are taken at the grip limit. The class lines' speeds (for example 54 m/s for class 3
on 1001's downhill left) need about 2.5 g, so cars often run 2..10 m wide and leave the topology
in the test. With walls (collworld) retail would scrape along them.
