# Retail world objects (TASKS.md #106)

The race's world objects are the cohort-0 `WorldObjectInfo` records of its TRACKB: the things in
the city that move or that the scenery does not hold (spinning signs, revolving doors, parked
train cars, the trolleys, track 1004's plane, the drag tracks' train). Addresses are SpeedPS.elf
(the PS2 build with symbols) unless marked.

## 1. Records

Chunk `0x0003B300` of `Tracks/TRACKB<race>.lzc`, 16-aligned, 0xA0 bytes each
(`WorldObjectInfo`, gc_symbols structs.txt):

| Offset | Field |
|---|---|
| +0x00 | TypeHash (bStringHash: WorldObject 0x3E83CBDE, Trolley 0x67DBE3EA, TrainEngine 0x24CEBC53, TrainCar 0x427A6453, NISCrowd, NISFlagGirl) |
| +0x04 | NameHash (the plane's is bStringHash("XO_PlaneA_1b_01")) |
| +0x08 | CollisionVolumeHash |
| +0x0C | Cohort: 0 = spawned with the race; 2301..2338 = a NIS scene's (docs/retail_nis_crowd.md) |
| +0x10 | Matrix (bMatrix4, row vectors: rows x, y, z, position) |
| +0x50 | LODNameHash[4] (the solids) |
| +0x60 | FarClipSize[4] (1 in every record) |
| +0x68 | Driveable |
| +0x6C | SoundHash |
| +0x80 | AnimInfo: NameHash[3] (t, q, s), AnimSkeletalName, AnimSkeletalSkel, AnimSpeed (+0x94), AnimPlayControl (+0x98), AnimDelayTime (+0x9C) |

Cohort 0 by stream (all races of a stream hold the same set):

- L1RA (1001..1109): 16 WorldObjects + 1 Trolley. Spinners (`Rotate_360_q`, speed 0.1, flags 0):
  XO_CORPARTA, XO_GKINGCHNAA, two XO_HOTEL_ROTATDOOR, XOU_BILLIARD_BALL_NEON. Statics (no anim):
  XO_SEMITRUCK, XO_TRAIN_BOXCARA x 2, XO_TRAIN_BOXCARB, XO_TROLLEYA_00 x 6 (parked). The plane
  XO_PLANEA_1B_00 at (2242, 124, 12) (XO_PlaneA_1b_01_t / _q, speed 0, flags 0xA0). The Trolley
  (XO_TROLLEYA_00, XOu_TrolleyA_01_t / _q, speed 0.5, flags 0x10: always running, 690 frames).
- L1RB (drags 1201 / 1206 / 1210 / 1214, drifts 1301..1304): a spinner, TRSABC_TRACK_JUMP
  (static, Driveable 1), and on the drag tracks the train: a TrainEngine (XO_TRAIN_ENGINEA) and 5
  TrainCars (XO_TRAIN_FLATBEDA), all on XO_Train_FlatbedA_1b_3001_t / _q, speed 0.32, flags 0xA0,
  placed at (918.3, -12.0, -22.4).
- L1RC (1202, 1305..1308): spinners XS_BILLIARD_BALL, XS_STAR x 2.
- L1RE, L1RX: none.

The solids are in the stream's library section X0 (2400; the scenery instances its props from
there too). The anims (0x00E34010) are in `Global/INGAMEB.BUN`, one channel each, written to the
anim's bone 1: Rotate_360_q (41 frames), XOu_TrolleyA_01_t / _q (690), XO_PlaneA_1b_01_t / _q
(198; its `_s` is in no file, so CreateFnAnimFromNamehash leaves the channel out),
XO_Train_FlatbedA_1b_3001_t / _q (100), and unused Box06..09_t, Move_UnD_t, Rotate_360_t,
Scale_s, TheBox_t.

## 2. The mover

- `WorldObject::WorldObject` 0x8017f2cc spawns an AnimationMover (0x80181240) for a record with
  an anim: CAnimCtrl speed = AnimSpeed, or DAT_80285618 1.0 when it is 0 (a skinned object's is
  x 0.5); flags = AnimPlayControl | 2, or 0x12 when it is 0 (a skinned object's 0x11 / | 1); the
  t / q / s anims on channels 0 / 1 / 2 (CreateFnAnimFromNamehash).
- `AnimationMover::DoTimestep` 0x801816fc: the node's matrix = bMulMatrix(bone 0's local, the
  start matrix +0x18) -- the anim's rotation and translation in the placement's frame.
- `CAnimCtrl::AdvanceAnimTime` 0x800856ac: step = dt x speed x 30. 0x80 frozen (returns);
  0x10 frame += step, past the end back to 0; 0x20 stops when the step would pass the end;
  0x40 ping-pongs, holding +0x68 at the end.
- `CAnimCtrl::SetPlay` 0x8008569c clears 0x80. Callers: `AnimationMover::SetPlay` 0x80181ea4
  from `Car::TriggerEvents` and `TrainEngine::SetTrainInMotion`.

## 3. The train

- `TrainCar::TrainCar` 0x80183ce8: SetCurrentEvalTime(n x DAT_802859e0 6.0) for the n-th car
  spawned (r13-0x6960 counts them), then finds the engine (FindNamedWorldEntity
  "XO_Train_EngineA_1b_3001") and sets its eval time to 6 x the cars so far, AddTrainCar. So
  the cars ride the same path 6 frames apart and the engine leads them.
- `TrainEngine::SetTrainInMotion` 0x80183f94: SetPlay on every TrainCar and the engine.

## 4. Triggers (Car::TriggerEvents 0x80026c04)

emTriggerEvents over the car's position + velocity x DAT_8026a24c; the EventManager's records
are TRACKB chunk 0x36003 (0x20 each: +4 type, +8 data, +0xC direction bits, +0x10 position,
+0x1C radius):

- 0x10009 (track 1004 only, at (2319.7, 153.2, 58.1) r 65): FindNamedWorldObject("XO_PlaneA_1b_01",
  "WorldObject") -> SetPlay: the plane flies its 198 frames once (flags 0xA0: stops at the end).
- 0x10006 (tracks 1201 r 100 and 1210 r 6): the human player only (or the player index in a
  two-player race); it measures the first TrainCar's path distance against the car's
  (TrackPathManager::CompareDistances, HowLongForThisCarToCoverThisDistance), sets the engine's
  CAnimCtrl +0x58 / +0x5c so the train meets the car, and calls SetTrainInMotion once the car
  is close enough in time or distance.
- 0x10003 ferns (FlattenFern / ShakeFern), 0x10005 the visible driving line, 0x10007 the sound
  spheres (ugengine.c).

## 5. Sounds

- `PlaneSoundObject` 0x8014cacc keeps the plane's spawn position (+0x220); `Update` 0x8014ceb4,
  track 1004 (TheRaceParameters 0x3ec) in game state 5: inside the 3D mixer's minimum distance
  -> EAXSound +0x8c = 1 (ProcessSpecialStreams' ID 4, the flyover).
- `TrainSoundObject::Update` 0x8014d04c, track 1201 (0x4b1): inside the minimum distance ->
  EAXSound +0x80 = 1 and SetTrainObjectPositions (the engine and the last car).
- `TrolleySoundObject` 0x8014bf40 / Update 0x8014bffc / PlayBellSnd 0x8014c5e8. The WorldObject
  ctor (0x8017f4b4) calls CreateSoundObject 0x8014b28c with the info's SoundHash (+0x6c), and
  "TrolleySoundObject" gets one. In L1RA that is the running Trolley.
  - The sounds are ENV_<city>'s (Csis ENV_STATIC) 1, the engine loop, and 0, the bell. Their
    member data is {id, vol, pitch, azimuth, 1}.
  - st3DMCTL_TrolleySndObj 0x802c2460 mixes them over 20..160 m (+0x38 / +0x3c); +0x58 / +0x5c
    are 100 / 200.
  - The pitch is the Doppler factor × 4097, capped at 0x1fa0.
  - The volumes are +0x58 × TrolleySoundVolume 0x57e4 × gfTrolleyMasterVolume 0x7fff for the
    engine, and × TrolleyBellSoundVolume 0x5014 × the bell's cInterpLine for the bell. Both go
    through AdjustVolume with SND_CHANNEL_TYPE_CAR.
  - The bell rings when a racer of pCurrentRace is within 80 m (+0x204) and inside 45 degrees
    of the trolley's heading in x / y: the dot product is over bSin(45 deg + pi/2). Once no racer
    is ahead, the bell fades out (cInterpLine 1 -> 0, 200) and EndBellSnd stops it.

## 6. The port

`tools/worldobj_pack.py` -> `TRACKS/<stream>/PROPS.BIN` (models baked like scene_pack.py's, the
anims sampled per frame); `worldobj.c` reads the records and the 0x10009 / 0x10006 triggers from
the race's TRACKB and runs sections 2..4. The train's trigger is asked every frame the player's car
(its position + velocity x 0.15) is in it: racescene.c's train_trigger_events times the start from
the car's ETA to the crossing (the engine's track distance at frame 52) less the lane's lead
((lane - 11) x 0.15 + 1.2 s), as section 4. On track 1201 the trigger is reached only in reverse,
just past the start. The AI's AIActionPickRouteToAvoidAnimation (aidriver.c) is ported too; the PC
data's one type-9 signpost (route 9 point 14 -> route 11, frames 45 / 56) is a forwards one, which
the drag never brings near the train. PORT: the plane's trigger fires once as the car enters;
drawn to 600 m.

Collision (WorldObject::SetCollisionVolume 0x8017f790): a record with a CollisionVolumeHash
(+0x08) gets a WorldObjectCollisionBody, type 4 -- a DynamicCollisionBody with no RigidBody, so
mass inverse 0 and nothing moves it but its AnimationMover; bounciness 0.1, friction 0.3, terrain 0.
"BB" boxes the model's local bounding box; another hash is FindGJKPolytope (the TRACKB's
0x80034020 volumes), else the stock box -2.217, -0.971, -0.2 .. 2.165, 0.971, 0.624. A record
with +0x68 set as well gets a FlatMobileTopology (0x8017e168): the top of the body's box as a
MobileTrackPolygon that the wheels stand on (MobileTopologyCoordinate::GetElevation 0x8017dc38 in
Wheel::CheckTerrain: the higher surface wins, either one over the point + 1 m counting 50000 m
lower). The PC data's: on 1001-style tracks four WorldObjects (0x84E701E8, 0x1A95B9F2 x 3) and
the Trolley (0x3B02BD7D); on 1201 / 1301-style tracks the TrainEngine (0x44B91965), its five
TrainCars (0x20EB2B61) and one flat-topped WorldObject (0x9261575F at 741, -3.2, -22.9). Port:
worldobj.c's worldobj_coll_init / worldobj_coll_sync (the velocities by difference, once a
frame) and collworld.c's CwWobj; worldobj_mobile_elevation in racescene.c's ground probe. The plane's flyover (section 5) is ambstream.c's ID 4: `IsInsideMinDistance 0x80145b8c`
compares the listener's distance to the plane (SoundObject::Update 0x8014be5c follows the
WorldObject) with st3DMCTL_PlaneSndObj_0 0x802c2610 +0x58, 150 m. The trolley's sound object is
ugengine_trolleys (worldobj_sounding gives its position and velocity), with these differences:
- the velocity is taken by difference;
- AdjustVolume is not applied;
- the bell's fade is read as 200 ms.

The train's sound object is the stream manager's (#98).
