# Retail chase camera (DriveCameraMover) -- RE notes

GameCube `Gamecube Files/Speed.elf` (the debug build, with symbols). `SpeedPS.elf`'s decompile
was only a guide: its paired-singles maths is one lane, so every vector step here was read off
the raw disassembly. The port is `3DS Files/source/drivecam.h/.c`. The host test is
`tools/src/drivecam_test.c`.

Units: metres, z up, u16 angles (0x10000 a turn). bMatrix4 is row-vector:
v' = v.x R0 + v.y R1 + v.z R2 + R3, stored m[row][col].

## Who makes it

- Player::ChangeCameraMover 0x8002bf0c calls `DriveCameraMover::__ct` 0x800970ec with these
  arguments:
  - lookbackSpeed 300.9 (0x8026a898)
  - view id = Player +0x24
  - car
  - povType
  - disableLag = Player +0x28
  - lookingBack = Player +0x490
  - last argument 1, stored at +0x398
- ResetState 0x80097300 follows.
- Player +0x20 is cPlayerSettings, 0x38 bytes, from 0x802f577c + player x 0x38.
  cPlayerSettings::ResetToDefaults 0x80033b24 sets:
  - +8 = 0, which is disableLag.
  - +9 = 1, which is Player +0x29.
- Player::UseBirdsEye 0x80032a98 = `!IsCop && Player +0x29 == 0`, so it is false by default.
  IsCop returns 0.
- SetLookBack 0x800a55a4 sets +0x34 to 1.0 or 0.
- Three setters write one member each:
  - SetPovType 0x800a559c: +0x30
  - SetDisableLag 0x800a55cc: +0x32c
  - SetLookbackSpeed 0x800a55d4: +0x330

## CameraInfo and the POVs

- Car +0xc points to CarTypeInfo. Its CameraInfo is at +0xb50.
  - PC: GLOBALB.BUN chunk 0x34600, records of 0xc90 bytes.
- CameraInfo::GetPov 0x80088f4c:
  - View mode 1: s32 count at +0, POVs at +0x10.
  - View mode 3 (split screen): count at +4, POVs at +0x60.
- Each POV is 0x10 bytes: s16 type, u16 angle, float fwd (+4), float height (+8), float lat (+0xc).
- If no POV has the type asked for, Update calls SetPovType(0) through vtable +0x4c and looks
  again.

The GOLF's view-mode-1 POVs (the split-screen set is also 5 POVs; some cars use height 1.7 for
types 0 and 1):

| type | angle | fwd | height | lat | outside | FOV (0x802ba974) | near clip |
|---|---|---|---|---|---|---|---|
| 0 | 0 | -5.8 | 1.9 | 0 | yes | 0x32dc | 0.5 |
| 1 | 0 | -4.7 | 1.9 | 0 | yes | 0x32dc | 0.5 |
| 2 | 500 | 0.716 | 0.79 | 0 | no | 0x4000 | 0.5 |
| 3 | 0 | -0.195 | 0.805 | -0.44 | no | 0x4000 | 0.4 (NearClipInCar) |
| 4 | 3040 | -5.8 | 3.45 | 0 | yes | 0x32dc | 0.5 |

- Update treats a POV as outside when `(u16)type <= 1 || type == 4`.
- OutsidePOV 0x800975a8 (vtable +0x54) uses the same test plus one case: birds-eye with
  lookback > 0.
- The boom is built from `(-fwd, lat, -height)`, so the eye sits at car-local (fwd, -lat, height).
  - Type 0 puts it 5.8 m behind and 1.9 m up.
  - Type 3 puts it 0.44 m to the left, in the driver's seat.

## The car quantities (`DriveCamCar`)

| field | retail |
|---|---|
| target | Car +0x4c (GetTarget: the position less *(Car +0x20)) |
| pos | Car +0x5c (CarState +0x1c) |
| vel | Car +0x6c, m/s |
| accel | Car +0x7c, world, m/s^2 |
| mat | Car +0x8c: rows forward, left, up, +0xbc |
| heading | Car +0x3b0, u16 |
| wheelsOnGround | Car +0x3c8 |
| speed | Car +0x3cc, m/s |
| driverMode | Car +0x3fc (Player::InitForRace copies Player +0x22) |
| bbMin / bbMax | GetCarSpaceBoundingBox 0x80028b60: *(Car +0x3c) +0xe4 / +0xf4 |

Row 3 of `mat` must be (0, 0, 0, 1):
- Update transposes the matrix and multiplies it as a full 4x4, so a translation in row 3 breaks
  the inside views.
- Retail code that needs a placed matrix copies this one and writes +0x4c / +0x5c into row 3
  itself, e.g. 0x80026cd0 and 0x80029d30.

## The members

| offset | port field | meaning |
|---|---|---|
| +0x30 | povType | |
| +0x34 / +0x38 | lookbackTarget / lookback | look back target (0/1) and blend |
| +0x44 | lookbackAngle | lb x 0x8000 |
| +0x48 (low half +0x4a) | prevYaw | the last outside yaw |
| +0x4c (+0x4e) | yawOffset | the lagging yaw the boom uses |
| +0x54 / +0x58 (+0x5a) | carPitch / camPitch | |
| +0x64 | speedAtReset | |
| +0x68 | correction | yaw-correction strength, [0, 1], 1 at reset |
| +0x6c | coord | TopologyCoordinate |
| +0x32c / +0x330 | disableLag / lookbackSpeed | |
| +0x334 | accelRing[20] | 60 Hz forward-acceleration samples |
| +0x384 / +0x388 | lag / lagTarget | |
| +0x38c / +0x390 / +0x394 | holdTime / sampleFrac / adjustScale | |
| +0x398 | noFocus | |

- ResetState sets the following:
  - +0x34, +0x38, +0x44, yawOffset, camPitch = 0
  - prevYaw = heading
  - carPitch = bASin(forward.z)
  - the ring and lag state = 0
  - adjustScale = 1
  - speedAtReset = speed
  - correction = 1 (0x802718dc)
  - Camera +0x274 / +0x278 = 0

## Update 0x80097698, step by step

m = CamGlobalMultiplier (r13 -0x7568). Update sets it to 1 every call. dt is WorldTimeElapsed.

1. **Look back.** `lookback` moves towards +0x34 at lookbackSpeed x dt and clamps there.
   With 300.9, the look back is instant.
2. **POV.** Take the POV for this type, falling back to type 0. Decide whether it is outside.
3. **This frame's forward acceleration.** a = x of accel through the transposed matrix, which is
   accel . forward plus mat[0][3].
   - If a x 0.045 m < -0.3 m: braking. val = a x 0.045. Constants: CamDecelScaleRatio 0.045,
     CamRangeCheckD -0.3.
   - Else if a x 0.6 m > 0.7 m: pulling. val = a x 0.6. Constants: CamAccelScaleRatio 0.6,
     CamRangeCheckA 0.7.
   - Otherwise class 0, val = 0.
4. **The ring.** n = int(dt x 60 + frac) samples, with the fraction kept in +0x390. Each sample
   shifts the 20-entry ring and stores val at [0], then by class:
   - **Class 0:** if any of [1..9] lies in (-0.3, 0.7), the lag target becomes 0.
   - **Class 1 (pulling):** only when lag is not > 0. An event fires when [1..9] are all
     >= 0.7 and none of [10..19] is > 0.7.
   - **Class -1 (braking):** the mirror image, with -0.3. Only when lag is not < 0.
   - **On an event:**
     - lagTarget = (sum of the ten) / 10, times max(0, 1 - |GetYaw| x 6) (CamYawAdjuster 6).
     - Clamp to [-1 m, 6 m] (CamDecelCap, CamAccelCap). holdTime = 0.
     - If disableLag and speed > 5 (0x80271944): x0.75 (0x80271948) when driverMode == 1, then
       adjustScale = 0.4 and x0.4 (CamDisableAdjust). Otherwise adjustScale = 1.
5. **Lag towards its target.** s60 = dt x 60.
   - **Target 0:** let b = 0.012 x s60 x adj (CamBackAdjust).
     - Over 3 (CamBackAdjustQuicker), lag falls by 2b.
     - Otherwise lag moves by b towards 0 and stops at 0.
   - **Target > 0:** let d = lag - target.
     - d > 0: hold.
     - d > -0.4 (0x8027194c): lag += 0.03 x adj x s60 x 0.3 (CamAdjustment 0.03).
     - d > -1 (0x80271954): lag += 0.03 x adj x s60 x 0.6.
     - Otherwise lag += 0.03 x adj x s60.
   - **Target < 0:**
     - speed x 2.237 < 5 mph (0x8027195c): target = 0.
     - Else if lag >= target: lag -= 0.03 x adj x s60.
     - Otherwise hold.
   - **Hold:** holdTime += dt. Over 2 s (CamHoldTimeout), or on a class-0 sample, target = 0.
6. **Offsets.**
   - k = max(0, 500 - speed x 2.237) / 500 (CamSpeedAdjust 500).
   - lagOff = disableLag ? 0 : lag x 1 x k (CamLagMultiplier 1).
   - lb = 1 - (bCos(lookback x 0x8000) + 1) / 2.
7. **The boom.**
   - fwd = -pov.fwd, plus lagOff x (1 - lb) when outside.
   - height = pov.height, plus lagOff x 0.2 when outside and lagOff < 0 (CamHeightMultiplierD).
   - lat = pov.lat; angle = pov.angle; maxAngle = 10000.
8. **H, the world about the car's target turned to the car.** I0 = identity with row 3 = -target.
   lookbackAngle = lb x 0x8000.
   - **Inside:** H = I0 x transpose(mat), with RotZ(lookbackAngle) applied first unless birds-eye.
   - **Outside:**
     - v = vel.xy. If v points backwards (v . fwd < 0), fold it forward:
       v += fwd x (-2 v.fwd) (0x80271968).
     - drift = gDriftSpeed(|v|): 0 up to 8 m/s, 1 from 13 m/s, linear between.
     - v = bNormalize2(v, drift); dir = fwd.xy x (1 - drift) + v.
     - yaw = bATan(dir); H = RotZ(I0, -yaw).
9. **M, the boom's turns.** It starts as identity.
   - **Outside, yaw:**
     - dyaw = yaw - prevYaw.
     - correction += (wheelsOnGround > 2 ? 1 : -1) x 0.24316 (0x80271980), clamped to [0, 1].
       This is per frame, not scaled by dt.
     - off = dyaw + yawOffset + int(correction x GetCorrectionYaw(dyaw + yawOffset) x dt).
     - M = RotZ(M, off); prevYaw = yaw; yawOffset = off.
   - **Outside, pitch:**
     - p = bASin(forward.z).
     - The error e = camPitch - p', where p' is:
       - p, when lookbackAngle != 0
       - p minus or plus p/9 (nose up), or plus or minus (0xffff - p)/3 (nose down), by whether
         correction is 0
     - camPitch += int(GetCorrectionPitch(e) x dt x 25).
     - M = RotY(M, sat_u16(camPitch + 250 x GetRoadNoise(pos, DIRT))) (RoadNoiseAmplitude 250).
     - Then RotZ(lookbackAngle) unless birds-eye.
   - **Inside:** yawOffset = 0, prevYaw = heading, camPitch = 0, carPitch = bASin(forward.z).
10. **Birds-eye look back** (birds-eye on and lookback > 0). With look = lookback, w = 1 - look:
    - height = -3 look + w height; fwd = 18 look + w fwd.
    - M = RotY(-(5200 look + w angle)).
    - In split screen the numbers are 16, -1 and 3540.
11. **Outside: the wall block.**
    - T = H x (M x Tr(fwd, lat, -height)); eye = invert(T) row 3.
    - SetInterestBBox(dist(pos, eye) / 2 + 1, mid of eye and pos, vel).
    - q = T . pos. off2 = -(q.y, q.z) / q.x, with 1/q.x held to [-1000, 1000] by fsel
      (0x802719a0 / a4).
    - EnforceMinGapToWalls(pos, eye, push); eye2 = eye + push.
    - If eye2 is within rad = max(bbMax.x, |bbMin.x|) + 0.7 (0x802719a8) of pos:
      - h = sqrt(rad^2 - horizontal distance^2).
      - ratio = (eye2.z - pos.z) / h.
      - eye2.z and push.z are raised by h - dz.
    - push goes back into the boom through T: height += p.z, lat -= p.y, fwd -= p.x.
12. **The final matrix.**
    - M = M x Tr(fwd, lat, -height), then RotY(-(angle + sat_u16(ratio x (maxAngle - angle)))).
    - **Outside:** view = IsoProjectionMatrix(eye2, pos, off2). That is a look-at from eye2 at pos
      (up = +z), whose target is shifted in view space by off2 x depth, then a second look-at at
      the shifted target. It looks along the boom as it was before the pitch.
    - **Inside:**
      - t = invert(H x M).
      - If t's eye is under GetElevation + 0.7 (0x802719a8), raise it and view = invert(t).
        Otherwise view = H x M.
      - Then RotX(0x4000) and RotY(0xc000), which take car axes (x ahead, y left, z up) to view
        axes (x right, y down, z ahead).
13. **The Camera.**
    - renderDash (+0x278) = inside && type 3 && not looking back.
    - carNotToRender (+0x274) = inside.
    - fov (+0xc4) from the table above; near clip (+0xbc) 0.4 for type 3, else 0.5 (0x80271964).
    - lookbackAngle = 0 when birds-eye.

### Helpers

- **GetCorrectionYaw** 0x80097010: -1.9088 x bATan(1, |s| x 0.000261), with the sign of s.
- **GetCorrectionPitch** 0x800970b0:
  - -s when |s| <= 7.
  - Otherwise -s / 8, rounded towards 0.
- **CarState::GetYaw** 0x8006be80:
  - 0 under 1 m/s.
  - Otherwise heading - bATan(vel.xy), in (-pi, pi].
- **GetRoadNoise** 0x8003dc44, used with terrain 8 (DIRT, frequency 1, amplitude 0.05):
  - A bilinear blend of RoadNoiseTable[(i j 11 + (i+1)(j+1) 13) & 15] over the 1 m grid.
  - RoadNoiseTable = -0.5 -0.2 0.5 0.2 -0.4 -0.1 0.2 0.5 -0.2 -0.5 0.4 -0.3 0.3 0 -0.2 0.1.
- **CameraMover::EnforceMinGapToWalls** 0x80090dbc:
  - First, ConstrainToTopology (type 1, gap 0.01) pulls the eye in front of the first polygon
    crossed between pos and eye.
  - Then, up to 3 times: for each polygon in the list whose shaft holds the eye, it pushes along
    the normal by (gap - d) and moves the eye by the mean push.
    - Polygons whose terrain has TerrainTypeInfoTable (0x802c5964, 0x94 each) +0xd set are
      skipped: 19, 21-28 (glass, see-through walls, plants, posts, pillars, grates, metal,
      chainlink, car).
    - It only applies where 0 <= d < gap.
    - The gap is MinDistToWall 0x80097624 for flag-2 walls: 0.7, opening to 3 with the
      birds-eye look back. Otherwise it is 0.7.
- The TrackPolygon tests the topology code uses: PointInShaft 0x8003bc8c, SegmentIntersects
  0x8003be54, TestSegmentToPoly 0x8003bfb4, ConstrainToTopology 0x8003cccc.
- The maths is ported exactly: eSin 0x8000ddb0, bSin / bCos 0x80167a28 / b20, bASin 0x80167c88
  with retail's 209-entry bASinTable 0x802c2f38, bATan 0x80167ddc, the eRotate X/Y/Z, eMulMatrix,
  eInvertTransformationMatrix, and eCreateLookAtMatrix 0x8000dc04.
  - The NaN branch semantics follow the Gekko: bge / ble are taken, blt / bgt / beq are not.
  - Square roots are sqrtf (NFSUG-3DS) in place of frsqrte with two Newton steps.

## Findings worth knowing

- **A car at exactly zero velocity faces the camera along world +y.**
  - bNormalize2(v, 0) is 0 / 0, which gives NaN.
  - bATan(NaN, NaN) is 0x4000.
  - So the outside camera swings to the car's side, seen at standstill in the test.
  - Retail does the same. The sim only has to leave a speck of velocity (1e-4 m/s is enough) to
    avoid it.
- **The correction strength (+0x68) moves 0.24316 a frame, not a second.**
- **Outside views never see the POV angle or `ratio`.**
  - The pitch is applied to M after T was taken.
  - IsoProjectionMatrix uses only eye2, pos and off2 (0x80098c48 then 0x80098c68).
  - So the view looks along the boom, level apart from camPitch and the road noise, with the car
    placed low on screen by off2.
- **Inside views with no topology.** GetElevation misses and returns the eye's own z, so the eye
  rises 0.7 m. This is retail's behaviour on a miss.

## Not yet

- ApplyCameraShake 0x8017c2a4.
- Camera +0xb0: TargetDistance = bDistBetween(the camera's last position, car pos).
- Camera +0xb4 = 15 and +0xb8 = 65, focal distance and depth of field. These only apply when
  +0x398 is 0; the player's is 1.
- SetCameraMatrix 0x800886cc's internals. The caller takes `view`.
- UseTweakables (r13 -0x7610, 0): Lag 7.3, Height 2.3, LatOffset 0, Angle 10000, MaxAngle.
- CameraFollowDefaultCar / CameraFollowThisCarInstead, the debug follow-another-car path, and
  CalculateLookbackAngle 0x800973d0 behind it.
- The split-screen POV table (CameraInfo +0x60). Split screen is only used in step 10's numbers.
- ConstrainToTopology's type 0, which no camera code uses.
- MobileTopology (other cars as obstacles) and VelocityNoise.

## Host test (`tools/src/drivecam_test.c`)

The test uses a GOLF CameraInfo and POV 0 at 60 Hz, over a flat ground plane. The figures below
are the eye's offset from the car in car space (x ahead, y left, z up).

- **Standing, velocity exactly 0:** (-0.006, -5.80, 1.90). The camera is on the car's right,
  looking along +y (see above).
- **Standing, velocity 1e-4 m/s:** (-5.80, 0, 1.90).
- **Launch at 6 m/s^2, then cruise at 30 m/s:**
  - lagTarget is 3.6. The eye pulls back to -9.12 at 3 s, holds while pulling, then returns
    at 0.012 a 60th: -8.82, -7.98, -7.36, -6.73, ending at -5.80.
  - Looking back puts it at (+5.80, 0, 1.90), facing back.
- **Steady turn, 30 m/s, 0.5 rad/s, 3 degrees of slip:** (-5.74, +0.82, 1.90). The view is turned
  8.2 degrees outward: 3 degrees of slip plus 5 degrees of yaw lag held by GetCorrectionYaw.
- **Hard stop at -9 m/s^2:**
  - lagTarget is -0.405. The eye comes in and down to (-5.42, 0, 1.82) while braking.
  - It returns under 5 mph.
  - At standstill (velocity exactly 0) it swings to the side.
- **No topology:** the same numbers.
- **A flag-2 wall 4 m behind:** the eye is pulled in to x = -3.30 (0.7 m off the wall), along
  the car-to-eye line, so z = 1.31.
- **The other POVs:**
  - Type 2 has its eye at the bumper (0.716, 0, 0.79), pitched down 500 units.
  - Type 3 has its eye in the driver's seat (-0.195, +0.44, 0.805), with fov 0x4000, near 0.4
    and the dash drawn.
  - Type 4 has its eye at (-8.68, 0, 3.45) with lag included.
