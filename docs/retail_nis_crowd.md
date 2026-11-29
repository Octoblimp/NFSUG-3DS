# UG1's world objects: the NIS crowd, flag girl and animated props (TASKS.md #104, #98)

Retail is SpeedPS.elf (GameCube debug build) unless marked. Hashes are bStringHash
(h = h * 33 + c from 0xFFFFFFFF), the same as the EAGL anim names'.

## 1. Where the data is

| What | Chunk | File |
|---|---|---|
| WorldObjectInfo records | 0x0003B300 (LoaderWorldObjects 0x8017fa7c) | every `Tracks/TRACKB*.lzc` (the same 716..733 records in each; TRACKB 1001: 733) |
| The characters' solids | 0x80134000 | the NIS scene sections W1..W38 (2301..2338) of each region stream |
| Their anims (`*_s`) | 0x00E34010 EAGL anim banks | the same scene sections |
| Skeletons Bip01..Bip04 | 0x00E34009 (LoaderEAGLSkeletons 0x801bbfb4 -> CAnimSkeleton::Initialize) | `Global/INGAMEB.BUN` (8 chunks) |
| NIS textures | section 2300 (W0, 0x8fc): a texture pack only | region stream |

## 2. WorldObjectInfo (0xA0, after the chunk's data aligned to 16)

| Off | Type | What |
|---|---|---|
| 0x00 | u32 | type: bStringHash of the WorldEntityType's name (below) |
| 0x04 | u32 | name hash (FindNamedWorldObject; IsHackedOutObject tests "TRSABC_Track_Jump") |
| 0x08 | u32 | collision volume (SetCollisionVolume) |
| 0x0C | u32 | cohort: 0 = launched at race start (InitWorldObjects -> LaunchCohort(0, 0)); else the NIS scene's section number (2301..2338) |
| 0x10 | bMatrix4 | placement (rows; translation in row 3 at +0x40). NIS characters: scene-relative |
| 0x50 | u32[4] | model hashes per LOD (bStringHash of the solid's name, e.g. CROWD_FEMALE_01 = 0x03D34947) |
| 0x60 | u16[4] | |
| 0x68 | u32 | (+0x1A: flat mobile topology when set with a collision volume) |
| 0x6C | u32 | sound object type (+0x1B, CreateSoundObject) |
| 0x74 | u32 | avoidable (+0x1D) |
| 0x80 | u32 | anim t (translation) hash |
| 0x84 | u32 | anim q (rotation) hash |
| 0x88 | u32 | anim s (scale) hash |
| 0x8C | u32 | skinned anim hash (an `*_s` bank anim) |
| 0x90 | u32 | skeleton hash (Bip01..Bip04); 0 = rigid |
| 0x94 | f32 | anim speed (CAnimCtrl +0x5C; 0 -> a default) |
| 0x98 | u32 | anim flags (0x10, 0x20 loop, 0x40, 0x80 kept) |
| 0x9C | u32 | CAnimCtrl +0x68 (a frame offset / delay) |

The WorldObject ctor (0x8017f2cc) sets an AnimationMover (mode 4, info +0x80) when any of
t / q / s is set, or the skinned anim and skeleton are.

## 3. Types (WorldEntityType, SomeWorldObjects static init 0x801840a4)

| Name | Hash | Spawn | TRACKB 1001 count |
|---|---|---|---|
| WorldObject | 0x3E83CBDE | Spawn__11WorldObjectii | 17 in cohort 0 (#106, docs/retail_world_objects.md); one in cohort 2325: the skinned girl (FLAG_GIRL_MODEL_3, Bip05), packed with the crowd |
| NISCrowd | 0x4186BFA8 | Spawn__8NISCrowdii 0x801843f0 | 683 |
| NISFlagGirl | 0x59EEB6B1 | Spawn__11NISFlagGirlii 0x80184430 | 32 |
| Trolley | 0x67DBE3EA | Spawn__7Trolleyii | 1 |
| TrainEngine / TrainCar | 0x24CEBC53 / 0x427A6453 | | drag tracks (1201, 1206, ...) |
| NISProp, NISdj, Barrel, DrawBridge (hacked out), SemiWheel | | | none in any TRACKB (2026-11-26 survey of all 31) |

- NISCrowd's ctor (0x801839b8): when the model's first texture is the cap / dreads texture
  (r13-0x6970 / -0x6968 name tables: NISCrowdMaleCapTextures, NISCrowdFemaleDreadsTextures), a
  50 % chance (bRandom(2)) swaps it for one of the alternates (AttachReplacementTextureTable).
- NISFlagGirl's ctor: model +0x6c = 1 when +0x24 == 4.

Cohorts in TRACKB 1001: 0 (17), then 2301..2338 with 1..31 each (e.g. 2301: 28 -- 1 flag girl,
27 crowd; 2322 "Drive into crowd": 13; 2325 "Girl not talking to you": 21).

## 4. AnimationMover (ctor 0x80181240, DoTimestep 0x801816fc)

- CAnimCtrl: skeleton +8 = the space node's; speed = info speed (0 -> DAT_80285618);
  +0x68 = info +0x9C; flags from info +0x98 (0x10 / 0x20 / 0x40 / 0x80), plus 2 (skinned) or
  1 (rigid).
- Rigid: GetSkeletonFromList(r13-0x5834) (a one-bone default) and the t / q / s anims on
  channels 0 / 1 / 2.
- Skinned (info +0x90 and +0x8C set): GetSkeletonFromList(hash); the skinned anim on channel 0;
  speed x DAT_8028561c. The start matrix = info matrix x DAT_8030800c (the NIS starting matrix,
  FindNisStartingMatrix) x DAT_8030804c; its height from TopologyCoordinate::GetElevation.
- DoTimestep: AdvanceAnimTime, UpdateAnimPose; without skeleton flag 1 the object's matrix is
  start x bone 0 (+0x40); with it, the node keeps the start matrix and the pose is drawn skinned;
  +0x6C set: the ground follow -- the first elevation as is, then each new one mixed by
  DAT_80285628 with the last.
- Velocity from the position change when dt > DAT_8028562c.

## 5. NIS cohorts

NisSceneManager (+8 cohort, +0xC loaded section): ActivateNis(section) sets the cohort = the
section and LoadNis streams 0x8fc (W0) and the section. LaunchCohort(cohort, parent) 0x8017ffb4
creates every non-hacked-out WorldObjectInfo whose +0x0C is the cohort.

## 6. CAnimCtrl's clock (AdvanceAnimTime 0x800856ac)

frame (+0x64) += dt x speed (+0x5C) x 30 (r13-0x764c); +0x60 the anim's length. AnimationMover
gives a skinned person speed = (info +0x94, 1 when 0) x 0.5 and flags +0x34 = 0x11 when the
info's +0x98 is 0 (every NIS person in TRACKB 1001), else its 0x10..0x80 bits | 1.

| Flag | Past the end |
|---|---|
| 0x10 | back to 0 (a loop) |
| 0x20 | stops there |
| 0x40 | ping-pong: holds +0x68 frames (+0x6C counts) at the end, then speed negated; at 0 negated again |
| 0x80 | frozen |

## 7. The solids

The same skinned meshes as NFSU2's crowd: a 60-byte vertex (pos3, normal3, D3DCOLOR, uv2, three
weights, three palette slots as floats), a subset's bone palette at +0x21 (19 bytes), the
skeletons' bone indices after it. Bip02 (24 bones) the men, Bip03 (24) the women, Bip04 (35) the
flag girl. UG1's skeleton chunk is not NFSU2's in its numbers: the bones' bind translations
are centimetres (Bip02's root at 95.05) and every inverse bind matrix is the identity, while the
solids and the `*_s` anims are in metres; crowd_pack.py's metre_skeleton divides the bind
translations by 100 and makes each inverse bind the inverse of the bone's global bind matrix
(with the file's identities the people were drawn with their limbs flung out). Scene 2316's FLAG_GIRL_MODEL names texture 0x318E81C6, which no file holds (not its
section, W0, INGAMEB or GLOBALB): retail draws that subset as DEFAULTALPHA, nothing.

## 8. The port (crowd.c, tools/crowd_pack.py)

- tools/crowd_pack.py: per scene section with people in TRACKB 1001's WorldObjects (35 of the
  38), the people's LOD-0 models as lit .nfsc with a skin table, the skeletons they use (from
  INGAMEB, tools/eagl/skel.py), their `*_s` anims baked one key an anim frame (quaternion as
  s16), and each person's type, model, skeleton, anim, CAnimCtrl flags, matrix, speed and +0x68.
  GLOBAL/NISCROWD.BIN, 22 MB; a scene's block is 64..813 KB and only the playing scene's is read.
- crowd.c: NFSU2-3DS's CPU skinning into each person's own copy of the model's vertex pool
  (model3d_use_pool), drawn with model3d_draw_lit in the race's light; only who is in view is
  skinned. nis_begin loads the scene's people, nis_end frees them; their clock runs from the
  scene's start (the countdown's jump does not move it).
- PORT: every person is stood on the road (GetElevation) once, where first drawn; the start
  matrix's DAT_8030804c factor and the per-step follow (+0x6C) are not done. The WorldObjects are
  TRACKB 1001's for every track: all 31 TRACKBs hold the same NIS cohorts (2301..2338, the same
  counts each); only cohort 0, the track's own props, differs.
  The NISCrowd ctor's 50 % cap / dreads texture swap is not done.
- Every person in view is re-posed each frame. (Until 2026-11-28 half were, in turn: on hardware,
  at the NIS's ~18 fps, that animated them at ~9 Hz, choppy. The skinning is CPU, ~3 ms for 22 in
  view on hardware, while the frame waits ~40 ms on the GPU.)

## 9. The people's lifetime (IntroNisCameraCoordinator)

- The ctor 0x8008b1a0 LaunchCohort's the scene's people; the dtor 0x8008b3bc ClearCohort's them.
- Update 0x8008b5f0: the clock (+0x2c) follows the countdown (r13-0x7620 / 30) while it runs, then
  advances by dt. Once the camera mover's cuts are over (mover +0x2c 0) or IsNisFinished, +0x20 is
  cleared and every player gets DefaultDriveCamera -- but the coordinator lives on.
- RCStateRaceInProgressCallback 0x80021d10 deletes the coordinator only when IsNisFinished 0x8008b5c0:
  +0x28 (the header's end frame / 30) <= +0x2c. So the crowd and the flag girl stay through the
  countdown and past the GO, to the end frame (scene 2304: cars done 202, GO 335, end 470 -- the
  flag girl's wave is timed to the GO). Port: racescene.c's s_nisTail (2026-11-28; before, the
  people went with the camera's cuts, so the flag girl was never seen).
- Test: nfsug_config.txt DebugNis=N plays scene N before every fresh race
  (run_azahar_test_quickrace.ps1 -Nis N).

## 10. The cars' wheels (UpdateAnimatedCars)

UpdateAnimatedCars 0x800874e8 poses each NIS car from two CAnimCtrls on the same anim
(CarAnimationStates, 6 words a car). CreateCarAnimationControllers 0x80087260 makes both at speed
0.5 (+0x5c, DAT_80270a40) with flag 0x20 (held at the anim's end), and AdvanceAnimTime's the second
by 1.0 s (DAT_80270a44), so it runs 15 anim frames ahead. Each tick:

- the car goes to the first's pose (ResetToPosition, physics off: SetMovementMode 0);
- the fronts' steer, Car +0x3b2 (CarState +0x372), is bATan of the second's x axis less the car's
  heading, wrapped to 0..360 degrees and scaled by 65536 / 360 (a bAngle);
- once posed (+0x10 set), not at the anim's end, dt > 0 and the x, y distance from the last pose
  squared over DAT_80270a5c (5e-11): each wheel's spin (Car +0x2fc + i x 4) grows by that distance
  over its radius (Car +0x20's wheel +0x20, (d / (2 r pi)) x 2 pi);
- the suspension travel (+0x33c), the wheels on the ground (terrain 1), then CalculateWheelMatrices.

Port: nis_car_heading_ahead (nis.c) and nis_pose_cars (racescene.c), carrender_set_wheels /
carrender_roll.
