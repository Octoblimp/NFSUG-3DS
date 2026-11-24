# Track routes (UG1 PC data, checked against Speed.elf)

These are retail's driving lines. A track route is a run of points that carries the road's width
and slope, plus an offset and a speed for each of 23 lines. Signposts join the routes to each other.
The AI, the traffic, the reset (`Player::HandleReset` 0x80032510 → `Car::ResetToRoutePoint`
0x800266f8) and the player's controller all read them.

- Code: `3DS Files/source/trackroute.c` / `.h`.
- Host test: `tools/src/trackroute_test.c`.
- Tasks: TASKS.md #62, groundwork for #61's reset.
- Checked 2026-11-14 on races 1001 and 1003.

## Chunks (TRACKB&lt;race&gt;, top level)

`LoaderTrackRoutes` 0x8003fcc4 handles all four chunks; `UnloaderTrackRoutes` 0x80040398 undoes them.
The PC data is little-endian and its layout is the same as GameCube's, so the port leaves out the
loader's byte swaps.

| Chunk | What | Record |
|---|---|---|
| 0x34121 | TrackRoutes, back to back (`TrackRouteManager::Loader` 0x8003f534) | 0x27c + n × 0x88 |
| 0x34122 | Signposts: SignpostArray / NumSignposts (r13 − 0x7a08 / − 0x7a04) | 0x20 |
| 0x34123 | TrafficIntersections (r13 − 0x7a00 / − 0x79fc); absent on 1001, 1007 and 1008 | 0x170 |
| 0x34124 | CrossTrafficEmitters (r13 − 0x79f8 / − 0x79f4); absent on 1008 | 0x108 |

The route records exactly fill chunk 0x34121; the next route starts at cur + 0x27c + n × 0x88. The
loader points each route into the buffer, then calls `AddRoute` 0x8003f4d8, which:

- stores the route at `routes[number]`;
- appends it to the racing list (type 0) or the traffic list (type 1).

| Race | Racing routes | Traffic routes | Points | Signposts | Intersections | Emitters |
|---|---|---|---|---|---|---|
| 1001 | 21 (1, 3–8, 11–14, 17, 20–27, 29) | 4 (100, 101, 103, 104) | 1361 | 66 | 0 | 4 |
| 1003 | 14 (1, 21–23, 30, 34–42) | 3 (100–102) | 1099 | 54 | 3 | 3 |

## TrackRouteManager (TheTrackRouteManager 0x80303304, 0x210)

| Offset | Field |
|---|---|
| +0x00 | bTList of the racing routes, in load order |
| +0x08 | bTList of the traffic routes |
| +0x10 | TrackRoute* routes[128], by route number |

The port keeps the two lists as arrays in the manager. The 4-byte links in the file cannot hold a
host pointer.

## TrackRoute (0x27c header, then the points)

| Offset | Type | Field |
|---|---|---|
| +0x00 | u32[2] | bTNode next / prev (junk in the file) |
| +0x08 | s16 | 1 in the data |
| +0x0a | s16 | number: its slot in `routes` |
| +0x0c | s32 | type: 0 racing, 1 traffic (TrackRouteTypeNames "Racing route" / "Traffic route") |
| +0x10 | s16 | numPoints; the loader allows at most 0x400 |
| +0x12 | s16 | = numPoints in the data |
| +0x14 | u8 | in chunk: `Unloader` 0x8003f9b4 deletes a route that has 0 here (always 1 in the data) |
| +0x15 | u8 | reversed: FuturePoints walk it backwards (IncrementPoint 0x801bed90) |
| +0x16 / +0x17 | u8 | InitTrackRoutes sets one of these when a type-5 signpost leads onto the route: +0x17 when the signpost is backwards (+0xd == 1), otherwise +0x16 |
| +0x18 / +0x1c | float | first / last: the track distances the route spans (SetFirstAndLast); first > last when it crosses the start line |
| +0x20 / +0x28 | float[2] | bounding box min / max |
| +0x30 | s32 | ? |
| +0x34 | s32 | 0 / 1 |
| +0x38 | 11 × 0x34 | per-line records {float, char[0x2c] tool tag, u8[4]}; the loader swaps their floats. The 11th record overlaps the next field. |
| +0x265 | u8[23] | hasLine: whether each driving line is present |
| +0x27c | 0x88 × n | the points |

## TrackRoutePoint (0x88)

| Offset | Type | Field |
|---|---|---|
| +0x00 | float[3] | position (`ResetToRoutePoint` stands the car at z = +0x8) |
| +0x0c | float[2] | forward heading (unit) |
| +0x14 | float[2] | backward heading (the previous segment's, so not always −fwd) |
| +0x1c / +0x20 | float | length to the next / previous point |
| +0x24 / +0x28 | float | road width left / right of the point, driving forwards |
| +0x2c | float | side slope: z per metre to the right |
| +0x30 / +0x34 | float | forward / backward slope |
| +0x38 | float | distance around the track |
| +0x3c | s16[23] | each line's offset to the right, in 1/256 m (backwards lines are measured off bwd) |
| +0x6a | u8[23] | each line's speed |
| +0x81 | u8[2] | signpost indices into the sorted array; 0xff = none |
| +0x83 | u8 | the number of its route |
| +0x84 | u32 | bits (GetBits 0x8025f090), listed below |

The bits at +0x84:

- bit 6: posted for racers, forwards. 926 of the 1361 points on 1001 have it.
- bit 0x13: posted for racers, backwards.
- bits 0x14–0x18: the traffic intersection number (31 = none).
- bits 0x19 / 0x1a: posted for traffic, forwards / backwards.
- bits 0x1b / 0x1c: posted for players, forwards / backwards.

### Driving lines

| Lines | Meaning |
|---|---|
| 0–4 | racing lines, forwards: one per car class (GetDrivingLineNumberForCar 0x8005a1a0 = GetCarClass) |
| 5–9 | the same lines, backwards |
| 10 | unused |
| 11–16 | traffic lanes, forwards |
| 17–22 | traffic lanes, backwards |

`MakeDrivingLineNumberBackwards` 0x8005a178 maps:

- lines below 5 to line + 5;
- lines 5–10 to themselves;
- lines 11–16 to line + 6;
- lines above 16 to themselves.

## Signpost (0x20)

| Offset | Type | Field |
|---|---|---|
| +0x00 | float | the track distance at the old point (SetDistances) |
| +0x04 / +0x06 | u16 | new point / old point |
| +0x08 | u8 | cleared by the ctor |
| +0x09 / +0x0a | u8 | new route / old route |
| +0x0b | u8 | type: 0, 2, 3, 5 or 7 in the data. 3 marks a route's end (old = new). RealController takes types 2 and 8 (WantToTakeSignpost 0x801afb9c). |
| +0x0c | u8 | 2 or 7 |
| +0x0d | u8 | 1 = for driving backwards |
| +0x0e | u8[6] | +0x10 is 1 on type 3 |
| +0x14 | s32 | −1 / 0 |
| +0x18 / +0x1c | u32 | ? |

## InitTrackRoutes 0x80040604

EndGameFlowLoadingTrackSpecific calls three functions in order: `InitTrackPaths` (0x80049dcc), then
`SetReverseTrackDirection` (0x80049df0), then this one (0x80049e08). It runs these steps:

1. Sets the type-5 flags (+0x16 / +0x17) on the route each type-5 signpost leads onto.
2. Runs `SetFirstAndLast` 0x8003f238 on all 128 slots.
   - It carries a TrackPathCoordinate along the points, starting at point 0. Point 0's own distance
     is not counted.
   - It keeps the min and max distance of two sets, and switches sets whenever the distance jumps
     by more than half the track length.
   - If the distance wrapped: first = max(min0, min1) and last = min(max0, max1). Otherwise first
     and last are set 0's min and max.
3. Runs `Signpost::SetDistances` 0x8003e60c, which carries one TrackPathCoordinate through every
   signpost's old point.
4. Sorts the signposts by distance, using `HeapSort` 0x80040450 (Numerical Recipes' heapsort) with
   `CompareSignposts` 0x800405ec = a.dist − b.dist. Every point's signpost bytes are then renumbered
   to the sorted ranks, and the array is rewritten in sorted order.

On both races, every point's signpost references still name a signpost that leaves from that point
after the sort (66 of 66 on 1001, 54 of 54 on 1003).

## Queries

**`GetForwardPosition`** (0x8003e6e8 2D, 0x8003e760 3D):

- 2D: out = pos + (fwd.y, −fwd.x) × side + fwd × along.
- 3D: the side vector is (fwd.y, −fwd.x, sideSlope) and the along vector is (fwd.x, fwd.y,
  fwdSlope).
- `GetBackwardPosition` is the same off bwd, with z from −sideSlope and bwdSlope.

**`GetDistanceAway`** (0x8003e988, 0x8003ea58):

- With a position: max(|pos − pt|, |CompareDistances(around, dist)| − 24).
- Without one: CompareDistances(around, dist), signed.
- `GetDistanceAroundTrack` 0x8003ec88 is dist, or length − dist when the track is reversed.

**`FindClosestPoint`** 0x8003ee4c (route, pos, maxDist, flags, dist):

- Returns NULL unless pos lies within maxDist of the route's box.
- Otherwise it returns the nearest point closer than maxDist that passes the flags:

| Flag | Effect |
|---|---|
| 0x1 | only points more than 0.1 m ahead of pos, along the point's fwd |
| 0x2 | only points less than 0.1 m ahead |
| 0x4 | only points posted for racers |
| 0x200 | only points posted for traffic |
| 0x400 | only points posted for players |
| 0x20 | measure with GetDistanceAway(pos, dist) |

- After each point it skips (int)(d / 24) − 2 points, when that is positive.

**`FindClosestPointAheadAtLeastThisFarAway`** 0x8003f0a4 returns the least GetDistanceAway − minDist
that is still ≥ 0, among points ahead on the track (CompareDistances > 0). It skips points the same
way, and its int and bool arguments are unused.

**`GetNearestRoutePoint`** 0x80058df8 searches only the racing list:

- routesToSearch 2 / 3: only routes with traffic lanes in the race direction / against it.
- Flags 0x80 / 0x100: only routes with / without lanes.
- Flag 0x40: only points whose road the position is on.
- Flag 0x800: search within 48 m (otherwise 999999).

**`GetNearestTrafficLane`** 0x80059f3c returns the present lane whose offset is nearest the
position's lateral offset. Backwards results are numbered as the forwards lanes.

## The player's place on the routes

A human's Car +0x2c is a **RealController**: `Car::SetControlMode(1)` 0x800242ac creates it (0x6c
bytes, ctor 0x801af120) over a TrackedController (ctor 0x801aec54). `Car::GetRoute` /
`GetRoutePoint` (vtable +0x34 / +0x3c) answer from RealController's **DrivingLocation at +0x48**,
which is {route, point, line}. Its other fields:

| Offset | Field |
|---|---|
| +0x2c | TrackedController's current point; its route is `routes[point->route]` |
| +0x30 | refind timer |
| +0x34 | acceleration |
| +0x38 | the speed at the last find |
| +0x44 | FuturePoints |
| +0x54 | the direction as of the last Think |
| +0x60 | a second DrivingLocation |

The ctor runs `FindWhereIAm(true)`, clears both DrivingLocations and sets +0x54 to the race
direction.

**Each frame, `RealController::Think` 0x801af3b0:**

1. Takes the direction from `GetDirectionWithRespectToTrack` 0x801afae4.
   - The heading it tests is the car's velocity, or its nose below 10 mph (speed × 2.237).
   - If that heading points against the TrackPathCoordinate's direction, the race direction is
     flipped.
   - If the direction changed, it re-aims and clears the FuturePoints and the sticky decisions.
2. Runs `DoStickyDecisions`.
3. Runs `UpdateFuturePoints` 0x801af63c.
   - While the FuturePoints are not empty, it takes the location from them.
   - Otherwise it calls `FindWhereIAm(true)` and sets the DrivingLocation to (that point's route,
     that point, `GetPlayerDrivingLineNumber`), or clears it when the point is NULL.
   - `GetPlayerDrivingLineNumber` 0x801af328 is the nearest traffic lane in a drag race, otherwise
     the car class.

**`TrackedController::FindWhereIAm`** 0x801aee64:

1. If there is a current point, it calls FindClosestPoint on that point's route (24 m, flags 0x24,
   the car's track distance). The point is dropped if the car is more than 5 m outside its road,
   measured by direction.
2. If that finds nothing, it calls GetNearestRoutePoint with flags 0x8e4 (within 48 m, on lane
   routes, in bounds), then again with 0x24 (0x64 when not racing).
3. It resets the timer to 0.1 s and records the speed.

`SetCurrentRoute` 0x801aee14 (vtable +0x2c, which `ResetToRoutePoint` calls) sets only +0x2c and the
timer.

### On the grid

The test places a car at each grid marker, runs init and then one Think, with no FuturePoints (see
the not-yet list).

- **1001:** all 8 slots get route 1, point 25 (pos (1683.7, −458.6, 63.5), dist 6.11, 10.5 m of road
  each side), line 0, direction 0. FindClosestPoint with plain distance picks route 29, point 4 for
  the rear slots. FindWhereIAm does not pick it, because route 29's first points are not posted
  for racers (bit 6 clear), which flag 0x4 requires.
- **1001 reversed:** route 1, point 27, direction 1.
- **1003:** route 39, point 16 for the front row and point 15 for the second.

Driving at 30 m/s along the route's points changes route once (1003: 39 → 35) and never loses the
route.

## Not yet

- **FuturePoints:** the look-ahead along the routes and signposts that the AI uses. RealController
  takes its point from it once the look-ahead is built. The port always takes the FindWhereIAm
  branch.
- **The sticky signpost decisions:** ClearStickyDecisions 0x8005be50 and DoStickyDecisions.
- **The replays' DoPointerSnapshot and DrivingLocation::DoSnapshot.**
- **Decoding the TrafficIntersection and CrossTrafficEmitter records.** They are loaded but not
  decoded.
- **RealController's line-speed blend.**
- **The route editor stubs.**
