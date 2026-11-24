# Retail traffic cars (TASKS.md #62)

How UG1 puts civilian traffic on a race's streets and moves it, from the GameCube debug build
(`Gamecube Files/Speed.elf`), and what the port has of it. The code is
`3DS Files/source/traffic.c` / `traffic.h` (the TrafficTeleporter and the TrafficMover) on top of
`aidriver.c`'s `ai_traffic_*` (the TrafficController; see `docs/retail_ai.md`). Every function
cites its retail address in the source. `PORT` marks code with no retail counterpart.
`NFSUG-3DS:` marks deliberate changes. Steps not ported say "not yet".

## 1. The pieces

| Retail | What it does | Port |
|---|---|---|
| RaceStarter::AddTrafficCars 0x800c1ad0 | TrackInfo +0xc0 [dir + density x 2] cars, random traffic car types | `opponents.c` `qr_add_traffic_cars` |
| TrafficTeleporter (AI/TrafficTeleporter.cpp, 0x801ab6dc..0x801ae7a0) | places each car at load, re-places cars the players leave behind | `traffic.c` |
| TrafficController 0x8018e84c.. (Think, BeTrafficCar, DriveTrafficLane, AvoidAvoidableAsTraffic) | drives a traffic car along its traffic lane | `aidriver.c` `ai_traffic_*` |
| PsychoDriver | steering and pedals from the DriveTarget | `psychodriver.c` (shared with the racers) |
| TrafficMover 0x8017ca90..0x8017d270 | kinematic bicycle model: the car's movement until something hits it | `traffic.c` `traffic_move` |
| MellowMover / PhysicsMover | the car physics after a collision | the car sim (`carsim.c`, `ai_move_physics` or the collision world) |

A traffic car's Car +0x28 (Car::SetMovementMode 0x80024440) picks the mover. Mode 0 is the
NullMover (collisions off, the car stays put). Mode 2 is the TrafficMover. Mode 1 / 3 are
PhysicsMover / MellowMover. `traffic_movement()` reports these as `TRAFFIC_MOVE_NONE` /
`TRAFFIC_MOVE_KINEMATIC` / `TRAFFIC_MOVE_PHYSICS`. Three things switch a car to mode 3:

- the controller's PullOver / AvoidAvoidable / AvoidAsTraffic actions (aidriver.c,
  `traffic_think`);
- Contact::Resolve's Car::SetToPhysicsMode → TrafficController::SetToPhysicsMode 0x8018fba0
  (`traffic_to_physics`);
- TrafficTeleporter::ResetCar.

DisableCollisions sets mode 0, and TeleportCar / CreateNewCar set mode 2.

## 2. TrafficTeleporter

### Load: PlaceNewCar 0x801abdc4 per car

The drag-track branch is not yet. Next comes PlaceNewAmbientCar 0x801abe80 when the track has
CrossTrafficEmitters (see "Cross traffic" below). When that places nothing and the race is not a
drag race, PlaceNewCarOntoRaceTrack 0x801ac164 runs. It makes up to 100 tries:

1. ForwardsOrBackwards 0x801adbb4. With Random(1.0) at or above TheRaceParameters +0x14 (0.5:
   RaceParameters::InitWithDefaults DAT_8026ad64, SetupCircuit DAT_80275b44) the car goes against
   the race direction.
2. GenerateRandomPoint 0x801ae0cc: Random(total) over the routes 0..99 that have traffic lane data
   in that direction. The point taken is index cum − r, so it can be one past a route's last point;
   IsValid rejects that.
3. NearestRoutePointInfo::IsValid 0x80059cd0: the route number is below 0x78 and the point is on
   the route.
4. The point is posted for traffic both forwards and backwards, and its index is ≤ numPoints − 2.
5. CanPlaceCarHere 0x801ad858 at TrackInfo +0xd4[dir] metres, counting inactive cars.
6. ChooseRandomValidTrafficLane 0x801ac71c / InSingleDirection 0x801ac768:
   - lanes 11..16 forwards or 17..22 backwards;
   - ten random tries of Random(600000) / 100000, then the first lane present;
   - then the other direction.
7. CreateNewCar 0x801ac480 at the lane's speed (TrackRoutePoint +0x6a lineSpeed[lane], the byte
   as m/s):
   - the car faces the point's fwd or bwd;
   - it sits at the lane's offset;
   - PutFlatOnTrack;
   - SetDirection, SetCurrentRoute and PickSkillLevel 0x801ae438;
   - its velocity is R[0] x speed (0 at or below 1e-5, DAT_80288f30);
   - Car +0x4b0 = 0;
   - mode 2.

**NFSUG-3DS:** retail makes no Car when all 100 tries fail. The port's car already exists, so it
is parked with collisions off and `teleportMe` set until the teleporter places it.

### The race stage turns them on: Race::SetRaceStage 0x800362fc

At stage 3 (the countdown) and again at stage 4 (GO), SetRaceStage walks the World's traffic list
(World +0x24 .. +0x18, 0x80036440..0x8003649c): each car's Car +0x4b0 = 1, then
SetMovementMode(2). Until then CreateNewCar's +0x4b0 = 0 holds, and TooCloseToAnotherCar 0x801adfc4
(without `includeInactive`) skips the car. TeleportCar never writes +0x4b0; only the
TrafficController's DisableCollisions 0x8018eb50 (0) and EnableCollisions 0x8018ebac (the
CollisionBody's vtable +0xa8 answer) change it afterwards.

`traffic_set_race_stage`, called by racescene's `traffic_pre` the step after `race_set_stage`
counted a stage-3 or stage-4 change (`Race.trafficGo`, PORT). **NFSUG-3DS:** an unplaced car and a
car with its collisions off are left on the NullMover; retail's car moves with its CollisionBody
disabled, which the port's collision world cannot express per car.

Found in Azahar run 58: without this pass every car stayed inactive, so teleports stacked cars on
one spot (two on route 35 point 39 lane 17), they collided into physics and the teleporter then
failed every round.

### Each frame: DoTimestep 0x801ab8f8

It runs only when the density is not 0, there are cars and players, the race stage is 4 and the
teleporter is enabled. It waits for its timer, then:

1. SetThinkTime 0x801adb6c sets the timer: 1 s (DAT_80289024), or 0.3 s in a drag race
   (DAT_80289020).
2. The per-player spacing array starts as {999999, 999999, 0} (DAT_80288ec8..).
3. Each player gets GetMinDistanceBetweenCars 0x801ae20c:
   - in a TRAFFIC_DENSITY zone at the player's TrackPathCoordinate, it is the zone's
     min + Random(max − min) for the density (the ints at zone data [(density − 1) x 2, +1]);
   - else, or with TooManyStalledCarsNearThisCar 0x801ae7a0 (a traffic car under 1 m/s within
     250 m that is not waiting for a teleport), it is 99999 (DAT_80289050).
4. The round robin from `last + 1` gives one car per round (22 in a drag race). For each car,
   CanWeTeleportThisCar 0x801abb20:
   - true when `teleportMe` is set;
   - else IsMovingAwayFromClosestPlayer 0x801abbf8 and not CheckIsVisibleOnRaceTrack 0x801ada2c
     (racing, and within 250 m along the track of a player, DAT_8028901c).
   - If it may be teleported, TryToTeleportCar 0x801ac930 runs. On failure: DisableCollisions and
     `teleportMe`.

**IsMovingAwayFromClosestPlayer.** ClosestPlayerCar 0x801ae2b8 picks the player by |CompareDistances|
(99999 to start). Then:

- Behind or level with the player (cmp ≤ 0): not moving away when it drives the player's direction
  and is not slower than the player.
- Ahead of the player: moving away only when it drives the player's direction and is faster.

**TryToTeleportCar.**

1. RandomPlayerCar 0x801ae1a8 picks a player.
2. Random(1.0) is always drawn. When it is below 1 (0.35 when the player is under 20 m/s;
   DAT_80288f48 / 4c / 50), TryToTeleportAmbientCar 0x801acd94 runs (see "Cross traffic" below).
   If that teleports the car, the try ends there.
3. The drag branch (TryToTeleportCarOntoDragTrack 0x801aca7c) is not yet.
4. TryToTeleportCarOntoRaceTrack 0x801ad230, with that player's spacing:
   - It starts from the player's route point (Car::GetRoute / GetRoutePoint). The walk runs in the
     race direction, or the other way when the player is at 24.5865 m/s or more (DAT_80288fb4) and
     driving the wrong way. When the player is slower, Random(1.0) < 0.5 picks the other way.
   - GuessTargetDestinations (below) goes 250 m on (DAT_80288fb8). Then it steps by
     max(spacing, the point's length), doubling while the walk does not move, until the point is
     more than 500 m ahead of the player (DAT_80288fbc).
   - It takes the first point posted for traffic in the lane direction that has a lane and passes
     CanPlaceCarHere at the spacing.
   - A car that is not waiting for a teleport is never moved closer to the player than it already
     is.
   - Then TeleportCar 0x801ad5a4, at the lane's speed with a max speed of 24.5865:
     - SetDirection;
     - DrivingChoice (1, NULL);
     - the DrivingLocation;
     - skill and max speed (+0x4cc);
     - MarkLastTeleportationTime;
     - Car::ResetToRoutePoint 0x800266f8: heading batan(fwd x sign), ResetCore 0x80026330,
       PutFlatOnTrack, the TrackPathCoordinate, the controller's SetCurrentRoute(−1) and JustReset,
       StopBlinking;
     - mode 2.

**CanPlaceCarHere 0x801ad858.**

- Before the GO, when TrackInfo +0xc8[dir] is 0, a point within TrackInfo +0xcc[dir] metres of
  the start boundary is refused. "Before the GO" means the race's goTime is unset, or less than
  0 s ago: (tick − goTime) x 0.00025, DAT_80288ff0.
- Otherwise the point must not be visible (CheckIsVisibleOnRaceTrack(float) 0x801adaa8:
  World::GetDATToClosestPlayer 0x8001ff40 < 250).
- It must not be TooCloseToAnotherCar 0x801adfc4:
  - a traffic car within the spacing either way;
  - any other car with the spot 0..spacing ahead of it (DAT_8028904c);
  - poofed cars are skipped, and inactive ones are skipped unless asked.

### GuessTargetDestinations 0x800590e8 (AI/AIUtil)

This walks the routes `d` metres from a point in the routes' forwards or backwards direction. At
each signpost for that direction:

- type 3 (the route's end) stops the walk there: remaining = −1 (DAT_8026ddec), and the end point
  is returned;
- a must-take signpost is followed: for traffic, posted for traffic with +0xc == 2; for racers,
  posted for racers with type 2;
- an ignored one is skipped: +0xc / type 7;
- any other queues both ways in a 20-entry ring: the straight-on continuation in front, a type-0
  branch in front, other types behind.

An unposted point drops out and the ring's front is taken instead. It gives up (returns 0) after
more than 100 ring pops or 0x19000 points.

### Measured on the PC data (host test)

TrackInfo +0xc8 is 0 and +0xcc is 500 m both ways on every circuit and sprint checked. +0xd4 is
31 m.

On 1005 forwards, every point posted for traffic both ways lies within 500 m of the start line, so
PlaceNewCar places nothing before the GO and the cars only appear by teleport. Retail does the
same; the port parks them, as above.

Each map has 3..6 CrossTrafficEmitters (TRACKB chunk 0x34124).

### Cross traffic: the CrossTrafficEmitters and the ambient cars

Ported 2026-11-23 (`traffic.c`, `aidriver.c`). Retail's cross traffic is ordinary traffic cars
that the teleporter puts on a cross street's route instead of the race track. They drive across
the race and are taken back once past.

**The emitter record** (0x108 bytes, `CrossTrafficEmitter` in `trackroute.h`). LoaderTrackRoutes
0x8003fcc4 loads them from TRACKB chunk 0x34124 into CrossTrafficEmitterArray (r13 − 0x79f8),
NumCrossTrafficEmitters (r13 − 0x79f4). The indices are the density (TheRaceParameters +0x10,
0..3), the cross direction (0: driving the cross route forwards, 1: backwards) and the track
direction (TheRaceParameters +0xc).

| Offset | Field |
|---|---|
| +0x00 | the cross route's number |
| +0x04 | s16 primary[cross]: the primary spot's point on it, −1 none |
| +0x08 | float along[cross]: metres on from that point for a teleported car |
| +0x10 | minTimeAhead[density][dir], s |
| +0x30 / +0x50 | the primary spot's mean / ± variance [density][dir], s |
| +0x70 / +0x90 | min / max spacing [density][dir], m |
| +0xb0 | the cars' max speed [density][dir], mph (x 0.4470273 = m/s) |
| +0xd0 | u8 enabled[density][cross][dir] |
| +0xe0 | the primary spot [density][dir] (run time) |
| +0x100 | s8 cars using it (run time) |

The file's +0xe0 and +0x100 are 0. On 1003 the emitters are route 102 at 419 m, route 100 at
2076 m and route 101 at 2608 m. All density-1 flags are 0, so 1003 has no cross traffic at
density 1. Emitters 0 and 1 are enabled at densities 2 and 3. On 1001, emitter 3 is enabled at
density 1 (backwards): 2 s minimum, primary spot 8 ± 1 s, spacing 25..35 m, 23 mph.

**The helpers.**

- ChooseNewPrimarySpotMaxTimeAhead 0x801c4778: for each density and then each direction,
  spot = time + (Random(v + v) − v). The TrafficTeleporter ctor 0x801ab6dc calls it for each
  emitter at its end. World::World builds the teleporter every race (0x8001e504), right after
  setting the World's seed (bRandom(0x7fffffff) at 0x8001e494). The port calls
  `traffic_choose_primary_spots` at the same point in `opponents_ai_init`, with or without
  traffic. **PORT:** the car counts are zeroed there too.
- GetDAT 0x801c47f8: the distance around the track of points[numPoints / 2] (0 with no route,
  DAT_8028b540).
- GetRoutePoint 0x801c492c(cross, primary, density, dir):
  - NULL unless primary[cross] ≠ −1 and the flag is set;
  - with `primary`, the primary point;
  - otherwise points[0] (cross 0) or points[numPoints − 1].
- IsPrimaryTeleportationSpotAllowed 0x801abd0c: false when any player slower than 20 m/s (Car
  +0x3cc, DAT_80288edc) is within 50 m of the spot (DAT_80288ee0).
- ChooseRandomAmbientTeleportationSpot 0x801ad01c(lo, hi, unused, timeScale, cross, primary,
  dir) picks Random(count) among the emitters that:
  - have under 6 cars;
  - have primary[cross] ≠ −1;
  - are enabled for the density, cross and dir.

  With `primary`, a = max(timeScale x minTimeAhead, 20 m) (DAT_80288fa0) and
  b = max(timeScale x the primary spot, 120 m) (DAT_80288fa4); otherwise both are 0. With
  c = CompareDistances(GetDAT, lo), the window is [lo + a, hi + b] when dir is the race's,
  else [lo − b, hi − a] with c negated. An emitter is a candidate when 0 < c < width. c is
  measured from `lo` itself, not from the window's start (checked in the asm). Retail keeps
  them in a 20-entry stack array.
- ChooseRandomPointFromStartingRoute 0x801ac0a8: points[lo + Random(max(1, hi − lo))] between the
  point and the route's middle, (numPoints − 1) / 2.
- TooCloseToAnotherCar(TrackRoutePoint*, lane, along, radius, except, inactive) 0x801adcc8: the
  World's traffic cars only. A car counts when it is on the point's route (its DrivingLocation's
  number), drives the lane's way (the controller's direction == the lane is not forwards), and is
  within `radius` in x, y of the lane's spot `along` metres on.
- TooCloseToAnotherCar(bVector2*, minDist, except, inactive) 0x801adea0: every World car within
  minDist in x, y.

**Load: PlaceNewAmbientCar 0x801abe80** (PlaceNewCar's second try, after the drag track). With
emitters it makes 100 tries:

1. cross = Random(1.0) < 0.5 (DAT_80288ee8 / eec).
2. ChooseRandomAmbientTeleportationSpot(−L, L, start, 0, cross, primary 1, the race direction),
   where L is the track's length. With a time scale of 0, a = 20 and b = 120. The `start` value
   (L x the start boundary / 100, DAT_80288ee4) goes unused.
3. GetRoutePoint, then a lane at it (InSingleDirection, forwards = !cross).
4. ChooseRandomPointFromStartingRoute.
5. Skip unless the bVector2 TooCloseToAnotherCar at TrackInfo +0xd4[dir] metres (inactive cars
   counted) finds no car at the lane's position there.
6. CreateNewCar at min(the emitter's mph x 0.4470273 (DAT_80288ef4), the lane's speed), with the
   emitter.

**Teleport: TryToTeleportAmbientCar 0x801acd94.** TryToTeleportCar runs it when Random(1.0) is
under 1 (0.35 with the player under 20 m/s). With emitters:

1. The car's emitter (+0x4d0) is saved and SetCrossTrafficEmitter(NULL) is called.
2. r = Random(1.0); cross = r < 0.5 (DAT_80288f78 / 7c).
3. From the random player: d (Car +0x7ec), its forward speed (+0x3cc) and its controller's
   direction.
4. With a primary spot allowed at d, lo = hi = d. Otherwise lo = d − 60 and hi = d + 60
   (DAT_80288f84), and the cross route's end point is used.
5. ChooseRandomAmbientTeleportationSpot(lo, hi, d, speed, cross, primary, the player's
   direction).
6. GetRoutePoint. A CompareDistances of its distance against d is computed and not used.
7. A lane (forwards = r ≥ 0.5). Then:
   - spacing = min + Random(max − min);
   - along = the emitter's along[cross] with a primary spot, else 0 (DAT_80288f80);
   - maxV = mph x 0.4470273 (DAT_80288f88);
   - speed = min(maxV, the lane's speed).
8. Unless the route TooCloseToAnotherCar(pt, lane, along, spacing, the car, active only) finds a
   car: TeleportCar(along, maxV, speed, pt, lane, the emitter), and the result is 1.
9. Otherwise the old emitter is put back.

**The car side.**

- CreateNewCar and TeleportCar call SetCrossTrafficEmitter 0x8018eb1c, which counts the old
  emitter's +0x100 down and the new one's up. They then call SetCurrentGoal(emitter ? 5 : 4):
  AIGoalBeAmbientTrafficCar (vtable 0x802dc100) or AIGoalBeTrafficCar (0x802dc150).
  - The two goals differ only in IsAmbientCar (vtable +0x24: 1 / 0) and in ChooseNewAction
    0x8004f180 / 0x8004f020, where only ObeyTrafficIntersections' lifetime differs
    (intersections: not yet).
  - Both have a speed limit of 24.5865 and ThrowOutDriveTargetEveryThink 1.
  - The port's flag is `AiCar.ambient`.
- GetRouteNumbersToUse 0x8018f190: the emitter's route alone; else routes 100..0x77 for an
  ambient car; else 0..99 (FindWhereIAm).
- Think 0x8018ec48: unless AllowTeleportation sets `teleportMe`,
  HasCrossedOppositePrimaryTeleportationSpot 0x8018f05c sets +0x4b8. That function checks that
  the car is on the emitter's route and has passed the other direction's primary spot:
  - forwards, beyond primary[1] (numPoints − 2 when −1);
  - backwards, before max(1, primary[0]).

  JustReset 0x8018f22c clears it.
- CanWeTeleportThisCar 0x801abb20, for an ambient goal: 1 when the car has crossed and a primary
  spot is allowed at its distance, or when `teleportMe` is set; otherwise not
  CheckIsAmbientCarVisible 0x801ada6c (World::GetDATToClosestPlayer < 250, DAT_80289000; no race
  stage check).
- DealWithBeingOutOfBounds 0x8018f870: an ambient car more than twice its half width off its
  route (DrivingInformation::Update 0x8004deb4) is stopped. AIDriver's version, 0x80068a1c, is an
  empty `blr`.
- AIActionAvoidAvoidableAsTraffic::CalculateScore 0x80056108: an ambient car does not avoid a
  race car moving faster than 20 m/s (DAT_8026daac).

**Host test** (`traffic_test`, 90 s, 6 traffic cars, 2 racers):

| Race, density | Placed at load (ambient) | Teleports (ambient) |
|---|---|---|
| 1003, 2 | 6 (3) | 35 (4) |
| 1001, 1 | 6 (2) | 4 (0) |
| 1003, 1 | 6 (0) | 11 (0) |

All three runs passed.

- The ambient cars drive their cross route at 10.7 m/s (24 mph) and park with `teleportMe` at its
  end.
- One car was teleported onto route 100 point 17, 20 m ahead of the player at 45 m/s.

**The `coll` sweep** (8 cars, 2 racers, density 3, 90 s, 1001..1008 and 1102..1109 both ways)
passed 31 of 32 runs. Every track placed or teleported ambient cars except 1008. The one failure,
1108 reversed, is a race-track car, not an ambient one: it left route 23 for route 18 point 21,
512 m from its lane. The changed RNG led it onto that path.

**The 1108 reversed "jump" (2026-11-23): retail behaviour, not a port bug.** The car never moves
512 m; its *location* does. Route 23 is a dead-end spur (joined to route 40 at point 26 by type-7
signposts) whose last point, 58, has only signpost 11: type 3 (the route's end), +0x10 = 1, the
flag AllowTeleportation 0x801be850 wants ahead. Traced think by think:

- FuturePoints::Update 0x801bcc78 sets `index` before ShiftLeft (TrafficController's
  KeepFuturePointsBehindMe 0x8018fc40 is 0), so FillInAggregateData 0x801bca88 scans from one past
  the car's point. Once only point 58 is left (count 1, index 1) it scans nothing and the +0x10
  flag clears.
- The think before, the car was 0.1 m short of point 57 (count 2), so AllowTeleportation's
  closest-ahead point was 57 and `count - c` was 2: no teleport. One think (16 frames, 5.4 m at
  20 m/s) later it had passed it.
- Past point 58, DrivingInformation::Update 0x8004deb4's found test fails, so FindWhereIAm (no
  TrafficController override) runs FindClosestTrackRoute 0x8004ae0c with no distance cap: route 18
  point 21 (528 m off) is the nearest posted-for-traffic point ahead on a route spanning the car's
  track distance. TrafficController::SetCurrentRoute 0x8018f720 takes it.
- About 1.25 s later the car is flagged teleportMe.

Every step was checked against the retail code (GetClosestPoint 0x801be268, GetDL 0x801be030 too);
the port matches, so the game code is unchanged (a comment in aidriver.c traffic_think). It needs
a think to land in the last ~9 m of a dead end, so it is rare. traffic_test now reports a location
reassigned over 100 m from the car as "location lost" (not off the road) and fails only if no
teleportMe follows within 3 s. Re-run of the coll sweep: 32 of 32 (1108 reversed: one location
lost, resolved).

**Azahar** (`run_azahar_test_quickrace.ps1 -AutoDrive -Traffic 2`, 1003):

- "PlaceNewCar placed 8 (3 ambient)";
- ambient teleports onto route 100 (+106 m) and route 102 (+121 m);
- ProcessSurvived True.

## 3. TrafficMover

The ctor 0x8017ca90 (SetMovementMode(2)) copies the car's x, y, heading (Car +0x3b0 x 2π/65536,
DAT_80284f48) and speed (Car +0x3d0).

Move 0x8017cbcc:

1. wb = wheel[0].x − wheel[3].x (CarPhysicsInfo). The steering angle is Car::GetSteering (the
   PsychoDriver's u16 steer x 2π/65536, wrapped to ±π: DAT_80284f84 / f88).
2. When |steer| ≥ wb / 100 (DAT_80284f8c), the car turns on a circle of radius wb / steer about the
   point level with the rear axle; the heading grows by the arc / R. Otherwise it moves straight.
   cos is sin(90 x 0.0174533 + a), DAT_80284f78 / f7c.
3. v += dt x throttle x TrafficAccelerationTable(v) − dt x brake x TrafficBrakingTable(v), at the
   old v. The pedals are CarDriver +0x1b8 / +0x1c0. v is clamped to 0..24.5865 (DAT_80284f90 /
   f94).
   - TrafficAccelerationTable 0x802c4b88 = {3.57622, 2.68216, 2.01162, 1.34108}.
   - TrafficBrakingTable 0x802c4b98 = {6.70541, 13.4108, 20.1162, 26.8216}.
   - Both are four entries over 0..24.5865 m/s (static init 0x8017d160), in m/s².
4. Into the Car:
   - x, y, then PutFlatOnTrack 0x80025eac (FindFlatOnTrackPosition 0x80025b3c) at the old heading;
   - the velocity is the position change normalised to |v| (0 at or below 1e-5, DAT_80284f98);
     speed and forward speed follow;
   - heading = (s16)(h x 10430.4) (DAT_80284fa8);
   - angular velocity z = (s16)(new − old) x 6.28319 x 1.52588e-05 / dt (DAT_80284fb8 / fbc);
   - each wheel rolls at v / radius, on the ground, on road.

**PORT:**

- `traffic.c` carries its own PutFlatOnTrack (`put_flat_on_track`), a copy of the block
  carsim_reset uses, since carsim.c is not this module's to change. With a wheel off the topology
  the car keeps a flat orientation and its old z.
- The rigid body's v / P follow the Car's velocity, so the collision code reads a moving body.
- Mode 3 from a kinematic car: PhysicsMover::InitializeStateFromCar 0x80081fec /
  RigidBody::SetState 0x80190f30. P = m x vel. L = R^T·I·(R·w) with the car's inertia.

## 4. Not yet

- The cross traffic's leftovers:
  - the racers' AIActionAvoidCrossTraffic (WinRoadRace / AIDriver ChooseNewAction), the AI
    racers' reaction to the ambient cars;
  - the cross-traffic tweakables;
  - the replay snapshots (CrossTrafficEmitter::DoSnapshot / DoPointerSnapshot);
  - GetLength 0x801c4898, which has no caller here.
- Drag races: TryToTeleportCarOntoDragTrack, the drag PlaceNewCar, the drag lane copy in
  ChooseRandomValidTrafficLaneInSingleDirection. With drag set, no traffic is placed.
- Traffic intersections: UpdateTrafficIntersections, FlagUpcomingTrafficIntersections,
  RemoveMeFromAllTrafficIntersections.
- Skins: PickRandomSkin (its Random draw is not made either) and SwitchSkin 0x801ae3e8 on a
  teleport. The car keeps the model main.c built.
- The debug toggles: ToggleTrafficOnOff and the cross-traffic tweakables
  (MakeAllTrafficCarsDisappear / Reappear are ported and not called).
- TrafficTeleporter::ResetCar 0x801ad760: ported, but no caller was found in Speed.elf.
- The TrafficMover's CalculateWheelMatrices / CalculateGeometryPosition and ComputeFakeRPM (no
  engine sound for traffic).
- IsPoofed (always false here).
- MellowMover itself: the car sim stands in for it, as for mode 1. Suspension::SetState on the
  switch is unverified.
- A HUD map marker for traffic: not added (`racescene_map_car` covers the racers only). Whether
  retail draws one is not checked.

## 5. Known retail behaviours the host test shows

- **Route ends.** TryToTeleportCarOntoRaceTrack has no last-point test (PlaceNewCar has one), and
  GuessTargetDestinations stops on a type-3 end signpost. So a car can be teleported onto a route's
  last point. Its FuturePoints then hold that one point.
  - When it moves past the point, DrivingInformation::Update misses and FindWhereIAm picks the
    nearest route point ahead, which can be across a block (1004 forwards, route 67: 57 m away).
  - Or it brakes to a stop at the end (1007 forwards, route 20, forward lane) until the
    teleporter's moving-away test lets it go, after the player has passed.
  - With walls, the first case hands the car to the physics on its first wall contact.
- **Lane joins.** Where two traffic routes join, a lane's line can start several metres from where
  it ended (1108, route 6 → 9: about 8 m). The controller closes the gap over a few seconds.
- **Avoidance goes physical.** AvoidAvoidable / AvoidAsTraffic switch a TrafficMover car to the
  MellowMover. In the test about a quarter of the traffic frames are physics frames with no
  collisions at all.
- A failed teleport parks the car (mode 0, `teleportMe`) until a later round succeeds. Outside
  TRAFFIC_DENSITY zones the spacing is 99999, so nothing can be placed ahead of a player there.

## 6. Host test (`tools/src/traffic_test.c`)

One AI racer stands in for the player, plus N − 1 more racers and up to 8 traffic cars on a real
race's routes. Placement happens during a 3 s countdown, then the race runs. The build line is in
the file's header. `traffic_set_race_stage` runs after the placement (stage 3) and at the GO
(stage 4), as in the game. With it, the 64-run sweep (8 traffic cars, 2 racers, density 3, 90 s,
1001..1008 and 1102..1109 both ways, with and without `coll`) still passes every run.

```
traffic_test ["PC Files" [race [seconds [traffic [racers [reverse [density [verbose [traceCar [coll]]]]]]]]]]
```

With `coll` 1, the cars run in a CollWorld (`collworld.c`), as racescene runs them. The racers are
in slots 0.., the traffic in slots 4..11, and each car's body comes from its GEOMETRY.BIN. Each
frame: the racers' `ai_step`, then each traffic car's `coll_world_car_collisions` →
`traffic_set_collisions` and `traffic_think`, then one `coll_world_multi_step`. A TrafficMover car
whose mode turns physical during that step was handed over by a contact, and is counted
("contacts -> physics"). Without `coll`, the racers move by `ai_move_physics` and the traffic by
its own mover, with no collisions.

Checks (exit 1 on failure):

- no NaN;
- every placed TrafficMover car within 15 m of its current lane, 3 s after its last teleport.
  Frames over 6 m are counted, and so are the route-end cases;
- at least one teleport once the player has covered 500 m;
- some car placed by the end.

Result: 8 cars, 2 racers, density 3, 90 s, every circuit (1001..1008) and sprint (1102..1109) both
ways. All pass. The runs made 2..46 teleports and 1..86 failed tries.

With `coll` 1, the same 32 runs all pass: no NaN, and no traffic car off the road. Contacts handed
24 TrafficMover cars to the physics, spread over 16 runs. The collision worlds resolved 65..2424
contacts per run (1106 forwards had a pile-up). There were crowbar failures in two runs: 3 on 1003
reversed, 4 on 1102 forwards. `cvc_test` and `collision_world_test` print the same output as
before the traffic changes, apart from the CollWorld size and hull-copy count lines.

## 7. racescene wiring

`racescene.c`'s "traffic" section (before `opponents_pre`) keeps the TrafficWorld, the
TrafficCars, their CarSims and their probe TopoCoords in RaceBig.

**Load** (`traffic_load`, after `opponents_ai_init`). Per QrTraffic (cti, parts, skin, car model
from `opponents.c` `qr_add_traffic_cars`):

1. Build the CarPhysicsInfo from the car's spec. The spec is all zero. RaceStarter::AddTrafficCars
   0x800c1ad0 inlines the RideInfo ctor at 0x800c1bbc, which zeroes UpgradeLevel[11] and
   JunkmanPart[11]. Init 0x80188e54, SetStockParts 0x80189034 (part pointers only, through SetPart
   0x8018a064), SetRandomPaint 0x80189fd0 and the DriverInfo ctor's RideInfo::operator= 0x8025e4c0
   leave the spec as it is. That is the same spec as `ri_set_defaults`' cfg + 0x2e0.
2. Call `carsim_init`.
3. Create a collision body with COLL_DRIVER_TRAFFIC (the polytope is shared, not cloned) in
   collworld slot RACE_MAX_CARS + i.
4. Create a CarRender.
5. Call `traffic_add_car` with the body's box as the Avoidable's box. This is PlaceNewCar.

`CW_MAX_CARS` is now 12: Race::Race's 4 racing cars plus `TRAFFIC_MAX` 8. That makes the CollWorld
345944 bytes (it was 225432). With the per-car arrays, traffic costs about 320 KB more heap on the
3DS.

**Each frame**, in World::DoTimestep 0x8001f600's order:

1. AvoidableUpdate (0x8001f644): `ai_avoidables_update`.
2. TrafficTeleporter::DoTimestep (0x8001f7cc): `traffic_pre`. A teleported car gets
   `coll_world_reset_car`.
3. The Think loops: the racers (World list +0x1c..+0x20), then the traffic (+0x24..). For the
   traffic, `traffic_think_all` passes the cars' collision counts in (`coll_world_car_collisions` →
   `traffic_set_collisions`), then calls `traffic_think`.
4. The movers and collisions: one `coll_world_multi_step`.
   - `traffic_steps` fills the traffic slots' CwCarSteps. A TRAFFIC_MOVE_NONE car is left out.
     A TrafficMover car gets `move` = `traffic_move` and `toPhysics` = `traffic_to_physics`.
   - Contact::Resolve's SetToPhysicsMode (CarCollisionBody 0x80072414) calls `toPhysics` on a
     kinematic body before the backup.
   - A car not in physics mode does not walk for witnesses itself. It collides only when a
     physics car's walk finds it.
   - The player and the racers have NULL `move` / `toPhysics`, so they step as before.
5. `traffic_post`: the poses, and a log line for a non-finite state.

**Drawing.** `traffic_draw` draws a car only once it is placed and while its mover is not NONE
(NFSUG-3DS: an assumption; the NullMover's car stays where it was parked).

**Log lines** to look for in Azahar's log:

- `traffic: N car model(s) handed over` (from `racescene_set_traffic_cars`);
- `traffic car N (name): class ...`, one per car at load;
- `traffic: N car(s), density N, ... PlaceNewCar placed N, N wait for the teleporter`;
- `traffic: ... car N on route ...`, one per placement or teleport;
- every 300 frames: `traffic: N TrafficMover, N physics, N parked; teleporter N rounds, N
  teleports, N failed`;
- `traffic car N: non-finite state` (should never appear).
