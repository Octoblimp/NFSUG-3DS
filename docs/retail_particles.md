# Retail particles ("Acid FX")

How NFSU1 GameCube (`Speed.elf`) loads, simulates, draws and fires its particle
effects. Source file per DWARF: `AcidFXE.cpp` (struct names below come from
`docs/gc_symbols/structs.txt`). All addresses are Speed.elf unless marked PC.
"Guess" marks anything not confirmed from code or data.

## 1. Chunks

Loader `LoaderAcidFX` 0x80013938, unloader 0x8001416c.

| ID | Contents |
|---|---|
| 0x80035000, 0x80035010 | Containers, walked into, otherwise ignored |
| 0x35021 | `AcidEmitterData` pack. Version must be 4. Each record -> `afxAddEmitterData` 0x800142cc (appended to global data list r13-0x5a50). Unload: `afxRemoveEmitterData` 0x800142e8 |
| 0x35020 | `AcidEmitter` pack. Version must be 5. Each record -> `SetEmitterData` 0x80014664 (looks up data by hash at +0xC), then `AddAutoEmitter(&WorldEffects)` 0x80014718. Unload: `RemoveAutoEmitter` 0x800148a8 |

Payload header at `(chunkData + 15) & ~15` (16-byte aligned after the 8-byte
chunk header): `{int pad0, int pad1, int Version, int Count}` (0x10 bytes,
`AcidEmitterDataPackHeader` / `AcidEmitterPackHeader`), records follow.
PC data is little-endian; the GC loader endian-swaps.

Where: `Global/GLOBALB.BUN` (90 data + 90 emitters, every emitter State 3 =
LIBRARY) and each `TRACKB*.lzc` (State 1 ON: the track's continuous emitters) (see `docs/formats/pc_chunk_inventory.md`).

## 2. Records

### AcidEmitterData (0x220) — the effect definition

| Off | Type | Field | Notes |
|---|---|---|---|
| 0x00 | bTNode | list node | |
| 0x08 | u32 | NameHash | bStringHash(Name) |
| 0x0C | u32 | TextureNameHash | |
| 0x10 | u32 | GroupNameHash | the "event" the data belongs to, e.g. `XETT_ROAD_SK`, `CARFX_NITRO` |
| 0x14 | ptr | TextureInfo* | runtime; `afxUpdateTextures` 0x8001425c via GetTextureInfo, from PostLoadFixup 0x800482f0 |
| 0x18 | s8 | SpreadAsDisc | |
| 0x19 | s8 | ContactSheetW | log2 columns |
| 0x1A | s8 | ContactSheetH | log2 rows |
| 0x1B | s8 | AnimFPS | |
| 0x1C | s8 | RandomStartFrame | |
| 0x1D | s8 | RandomRotationDirection | |
| 0x1E | s8 | MotionLive | particles follow the car's live velocity |
| 0x20 | f32 x4 | OnCycle, OnCycleVariance, OffCycle, OffCycleVariance | seconds; 0 = never toggle |
| 0x30 | f32 x2 | NumParticles, Var | particles per second (per unit intensity when triggered) |
| 0x38 | f32 x2 | Life, Var | seconds |
| 0x40 | f32 x2 | Speed, Var | |
| 0x48 | f32 | InitialAngleRange | degrees |
| 0x4C | f32 | SpreadAngle | degrees |
| 0x50 | f32 x2 | MotionInherit, Var | |
| 0x58 | u32 | CarEffectPosition | see table 6.2 |
| 0x60 | v4 | VolumeCenter | spawn box centre (emitter space) |
| 0x70 | v4 | VolumeExtent | spawn box size |
| 0x80 | f32 | FarClip | |
| 0x84 | f32 | Gravity | |
| 0x88 | f32 | Drag | |
| 0x8C | f32 | MaxPixelSize | 0 -> 512; effectively unused (see 4) |
| 0x90 | v4 | KeyPositions | 0..3, multiplied by 1/3 -> key times 0..1 |
| 0xA0 | f32[4][4] | ColourMatrix | 4 keys x RGBA, 0..255 |
| 0xE0 | v4 | Size | 4 size keys |
| 0xF0 | v4 | RelativeAngle | 4 angle keys (deg); never used by the renderer |
| 0x100 | f32[4][4] | ColourBasis | baked cubic coefficients (in file) |
| 0x140 | f32[4][4] | ExtraBasis | baked; column 0 = size, column 1 = angle |
| 0x180 | char[64] | Name | |
| 0x1C0 | char[48] | TextureName | |
| 0x1F0 | char[48] | GroupName | |

Variance rule (all "X, XVariance" pairs): `value = rand01*X*Var + X*(1-Var)`, i.e.
uniform in `[X*(1-Var), X]`.

### AcidEmitter (0xC0) — an instance

| Off | Type | Field |
|---|---|---|
| 0x00 | bTNode | node |
| 0x08 | u32 | NameHash |
| 0x0C | u32 | EmitterDataNameHash |
| 0x10 | s32 | State: 0 OFF, 1 ON, 2 DISABLED, 3 LIBRARY (`AcidCycleStateNames` 0x8029f1c8) |
| 0x14 | f32 | RemainingCycleTime |
| 0x18 | f32 | EmissionCountdown |
| 0x1C | ptr | EmitterData* |
| 0x20 | ptr | LastActiveGroup* |
| 0x24 | u32 | RandomSeed |
| 0x28 | s32 | DontEmit |
| 0x30 | bMatrix4 | LocalWorld (row 2 = emit direction, row 3 at +0x60 = position) |
| 0x70 | v4 | InheritVelocity |
| 0x80 | char[64] | Name |

### Runtime only

`AcidActiveGroup` (0x1C): +0 node, +8 EmitterData*, +0xC Emitter*, +0x10 Car*,
+0x14 particle list head (2 words). One group = particles from one emitter for one car.

`AcidParticle` (0x20, packed):

| Off | Type | Field |
|---|---|---|
| 0x00 | bTNode | node |
| 0x08 | s16 | life remaining in 1/1024 s ticks (life clamped to <= 60 s) |
| 0x0A | u16 | angle (bAngle); bit 0 = rotation direction |
| 0x0C | u16 | speed * 128 (clamped 65535) |
| 0x0E | u8 | motion inherit * 255 |
| 0x10 | f32 x3 | position (world) |
| 0x1C | s8 x3 | direction * 127 |
| 0x1F | u8 | anim frame |

`AcidEffectSystem` (0x60): +0 ActiveGroupList, +8 AutoEmitterList,
+0x10 InterestPoints[3] (camera positions of views 1, 2, 0; `UpdateInterestPoints`
0x80015808), +0x40 CurrentEmitter, +0x4D OnlyShowCurrentEmitter (debug),
+0x50 NumAutoEmitters, +0x54 NumVisibleParticles, +0x58 RenderTime, +0x5C UpdateTime.
Two instances: `WorldEffects` 0x802f4b50 (game) and `FrameEffects` 0x802f4af0
(frontend / zone preview).

Pools (`afxInit` 0x800138a8): particles 0x20 x 1000, active groups 0x1C x 400,
emitters 0xC0 x 600. Globals: NumAcidEmitters 0x803c0b14, AcidRandomSeed 0x803c0b18.

## 3. Lookups

Hash = EA bStringHash (`h = 0xFFFFFFFF; h = h*33 + c`).

| Function | Addr | Behaviour |
|---|---|---|
| afxGetEmitterData(name, group, after) | 0x800142fc | scan global data list; match NameHash and/or GroupNameHash (0 = wildcard) |
| afxGetEmitter(name, group, after) | 0x80014394 | scan WorldEffects auto list (0x802f4b58). Group only: data->GroupNameHash. Name only: data->NameHash. Both: emitter NameHash + data group |
| afxGetEmitters(list, group) | 0x80014574 | every LIBRARY emitter whose data has that group -> `afxCopyEmitter` 0x80014444 (pool copy of name/data/LocalWorld; seed, countdown etc. zeroed), appended to list |

So the game never names individual emitters: it asks for a **group** and
gets copies of all library emitters in it.

## 4. Simulation

### RNG
xorshift32 on the emitter's seed: `x ^= x<<17; x ^= x>>13; x ^= x<<5`;
`rand01 = (x & 0x7fffffff) * 2^-31`. Seed taken from AcidRandomSeed when 0
(AddAutoEmitter).

### AddAutoEmitter 0x80014718
No data or State 2 -> appended at tail as DISABLED. State 0/1 -> RemainingCycleTime =
varied OffCycle (state 0) / OnCycle (state 1), countdown 0, inserted at head.
State 3 -> tail. NumAutoEmitters++. (Head/tail order matters: DoTimeStep stops at
the first emitter with State >= 2.)

### TriggerEmitter(t, sys, emitter, car) 0x8001497c
- Visible if distance(emitter pos, any interest point) < FarClip.
- Emits only if visible and (State == ON or t < 0). Negative t = one-shot trigger
  with amount `-t` (callers pass `-intensity`); positive t = time step, capped by
  RemainingCycleTime when that is non-zero.
- If countdown < amount: reuse LastActiveGroup when it is the same emitter and car,
  else allocate a group (skip if pool full) and append to ActiveGroupList.
- `while (countdown <= amount) { amount -= countdown; spawn(); countdown = 1/rate; }`
  with rate = varied NumParticles (<= 0 -> 0.1, clamp [0, 240]).
  A fresh emitter has countdown 0, so a trigger always spawns at least one particle
  (several data sets have NumParticles 0, e.g. sparks, and rely on this).
- After: countdown -= amount for t >= 0, else 0. Empty group freed.

Spawn order of random draws (keep this order to match):
1. Direction. Normal: three angles `r*Spread - Spread/2` (deg) about X, Y, Z;
   dir = RotX*RotY*RotZ applied to LocalWorld row 2. Disc: yaw = `r*Spread - Spread/2`,
   phi = `r*360 - 180`, v = (cos phi, sin phi, 0), RotY(yaw)*v, then LocalWorld 3x3.
2. Position: `VolumeCenter + (r*Extent - Extent/2)` for x, y, z, then * LocalWorld.
3. Frame: `r * (W*H)` if RandomStartFrame (else 0).
4. Life (variance), 5. angle `(r*Range - Range/2) * 182.04`, 6. speed (variance),
7. inherit (only if `MotionInherit*(1-Var) != 0`), clamp 0..1.
8. If !MotionLive: `vel = dir*speed + inherit*InheritVelocity`, then re-split into
   dir/speed.
9. RandomRotationDirection: angle bit 0 = seed bit 0.
DontEmit or particle pool full -> no particle (draws still consumed: guess).

### DoTimeStep(dt) 0x800158cc
Callers: `World::DoTimestep` 0x8001f600 (WorldEffects, game dt);
`eDisplayFrame` 0x8000474c (FrameEffects, fixed 1/60 at 0x80266590).

1. ticks = dt*1024.
2. Auto emitters, in list order until the first State >= 2: State 1 ->
   `TriggerEmitter(dt, sys, e, 0)`. RemainingCycleTime counts down; on expiry flip
   ON<->OFF, new time = new state's varied cycle + leftover, countdown 0. When the new
   state's base cycle is 0 the time is 0 and the emitter never flips again (the port added the
   leftover regardless until #107).
3. If `TheGameFlowManager+0x1c` (0x803067ec) == 3 (guess: frontend, the editor
   case) the bases are rebuilt: `ColourBasis = hermite_basis(Keys/3, ColourMatrix)`;
   ExtraBasis from rows (Size[i], RelativeAngle[i]*182.04). Otherwise the baked
   file values are used.
4. Each particle: life -= ticks, free if < 1. Frame += `oldLife/k - newLife/k`
   with k = 1024/AnimFPS, masked by W*H-1. Unpack `v = dir/127 * speed/128`, then
   - `vx += -sign(vx)*Drag*vx^2*dt`, same for y,
   - `vz += (-sign(vz)*Drag*vz^2 - Gravity)*dt`  (Z up),
   - `pos += v*dt`; MotionLive: `pos += carVel(car+0x6c) * dt * inherit`,
   - repack speed and dir.
5. Empty groups freed; UpdateTime stored.

Curves: `hermite_basis` 0x800136c8 computes H*G*inv(T)*Keys with T rows
(k^3, k^2, k, 1); the Hermite matrices cancel, so it is just the cubic through the
4 keys. `hermite_parameter` 0x80013864 evaluates `(t^3, t^2, t, 1) . Basis`.

## 5. Rendering — RenderEffects(view) 0x80015fb4

Called per view from eDisplayFrame after RenderCars, FrameEffects then WorldEffects.
(PC: same function at 0x404110, which the port's `display.h` names for PARTICLESYSTEMS.)

- View matrix loaded, model = identity, lighting off. No sorting, no depth-write
  change seen (guess: default state).
- Per group:
  - Car-owned group skipped when car+0x510 does not have this view's bit.
  - By CarEffectPosition: 1, 5, 6 skipped if the view's camera car (camera+0x274)
    is this car and camera+0x278 != 0 (guess: in-car/bumper cam). 9, 11, 26 drawn
    only in view 3, else skipped when the camera car is this car. 10 skipped in
    view 3 and when the camera car is this car. Others always drawn.
  - No texture -> skip. OnlyShowCurrentEmitter filter (debug).
  - eSetTexture + eSetBlendMode(tex, 0): blending comes from the texture.
- Per particle:
  - `t = 1 - (lifeTicks/1024) / data.Life` (base Life, so particles with varied
    life start part-way along the curves).
  - halfSize = `hermite(t, ExtraBasis).x * 0.5`; skip if `halfSize / viewZ <= 0.03`.
  - colour = `hermite(t, ColourBasis)` clamped 0..255; **A = int(alpha * 0.5)**;
    skip if A == 0. Vertex colour RGBA8.
  - UV cell: col = frame & (W-1), row = (frame >> log2W) & (H-1);
    u0 = col/W, v0 = row/H, cell size 1/W x 1/H.
  - World-space quad (GX quads, 4 verts) from camera matrix axes:
    R = (M00, M10, M20)*half, U = (M01, M11, M21)*half;
    V0 = c+R+U (u0,v0), V1 = c-R+U (u1,v0), V2 = c-R-U (u1,v1), V3 = c+R-U (u0,v1).
  - **Rotation is never applied** (angle only read for bit 0; dead code 0x80016464).
  - NumVisibleParticles += drawn.

## 6. What fires effects

### 6.1 Car effects
`CarEffectParameters` 0x802c42f8 (name/hash pairs, hashed by `InitCarEffects`
0x8016def0; CarEmitterPositionSlotPool 0x14 x 750). Group name = effect name.

| # | Group | Fired by |
|---|---|---|
| 0 | (none) | |
| 1 | CARFX_DRIVE_OVER | terrain (6.3), via TerrainEffectEmitters |
| 2 | CARFX_DRIVE_OVER2 | terrain |
| 3 | CARFX_SKID_SMOKE | terrain, per wheel |
| 4 | CARFX_TIRE_SPEW | terrain, rear wheels |
| 5 | CARFX_BOTTOM_OUT | terrain |
| 6 | CARFX_DAM_RADIATOR | damage |
| 7 | CARFX_DAM_ENGINE | damage |
| 8 | CARFX_BLOWN_TIRE | (wheel param; caller not traced) |
| 9 | CARFX_DRIVE_ON_FLAT_TIRE | flat tyre |
| 10 | CARFX_NITRO | nitrous, backfire |
| 11 | CARFX_EXHAUST_SMOKE | (caller not traced) |
| 12 | CARFX_EXHAUST_BLOWOFF | (caller not traced) |
| 13 | CARFX_NOS_BLOWOFF | nitrous |
| 14-28 | CARFX_BREAK_SIDE_MIRROR_LEFT, _RIGHT, LICENSE_PLATE_FRONT, LICENSE_PLATE_RIGHT, HEADLIGHT_LEFT, _RIGHT, BRAKELIGHT_LEFT, _RIGHT, _CENTRE, WINDSHIELD, WINDOW_REAR, WINDOW_LEFT_FRONT, _LEFT_REAR, _RIGHT_FRONT, _RIGHT_REAR | part breakage (caller not traced) |

`CarRenderInfo` ctor 0x8016e830 caches `afxGetEmitters(hash)` per effect at
CRI+0x544+i*8 and position lists at CRI+0x62c+p*8.

`Car::TriggerEffect(effect, intensity, param, pos*)` 0x8016e0a0: needs CRI
(car+0x4b8), intensity != 0, effect != 0, car+0x50c == 0. Effects 1..5 use the
TerrainEffectEmitters list `[effect-1][param & 0xffff]` (terrain type) instead of
the CARFX list. `param >> 16` (effects 3, 4, 8, 9) = 5 + wheel, overriding the
data's position. Car matrix: translation car+0x5c when a wheel override is given,
else car+0x4c (guess: visual position); rotation rows car+0x8c..0xb8. For every
emitter x every position entry: LocalWorld = emitter local (translation =
position marker) x car matrix, InheritVelocity = pos* or car velocity (car+0x6c),
`TriggerEmitter(-intensity, &WorldEffects, e, car)`, then restore LocalWorld.

### 6.2 CarEffectPosition (data +0x58)

| # | Where | # | Where |
|---|---|---|---|
| 0 | car origin | 14 | left-front window |
| 1 | front axle middle (wheels 0,1) | 15 | left-rear window |
| 2 | rear axle middle | 16 | right-front window |
| 3 | left side middle | 17 | right-rear window |
| 4 | right side middle | 18 | both headlights |
| 5-8 | wheel 0-3 (guess FL, FR, RR, RL) | 19 | both brakelights |
| 9 | ENGINE marker | 20 / 21 | left / right headlight |
| 10 | exhaust markers (EXHAUST, EXHAUST_LEFT/RIGHT, LEFT_/RIGHT_EXHAUST, CENTRE_EXHAUST) | 22 / 23 | left / right brakelight |
| 11 | RADIATOR | 24 / 25 | left / right side mirror |
| 12 | front window (WINDOW_FRONT / FRONT_WINDOW) | 26 | front licence plate |
| 13 | rear window | 27 | rear licence plate |

Positions 9+ come from the car model's position markers, matched by hash.

### 6.3 Per-frame car triggers — TriggerCarTerrainEffects 0x800271ec
Called from World::DoTimestep for cars passing `ShouldVisualEffectsBeGenerated`
0x800293e0 (driver type != 3, not poofed, car+0x4b0) within 150 of the player.

| Effect | Condition / intensity |
|---|---|
| SKID_SMOKE (3), per wheel on ground | slip = abs(car+0x370[w].xy) > SkidSmokeMin of the wheel's terrain (car+0x350[w]). Skid time car+0x898[w] += ticks*0.00025. intensity = (slip-min)/(max-min) x {0 if t<0.15, 0.25 if <0.7, 0.5 if <2, 0.75 if <4, else 1} (`TimesForSmokeIntensity` 0x8026b4e4), clamp 0..1, saved car+0x3a0[w]. param = 0x50000 + (w<<16) + terrain |
| TIRE_SPEW (4) | rear wheels (w >= 2), distance < 40, slip.x > TireSpewMin; position = wheel position offset |
| DRIVE_OVER (1), DRIVE_OVER2 (2) | >= 3 wheels down; terrain under car (GetElevation); speed mph = car+0x3d0*2.237 scaled between the terrain's min/max mph, with overlap reduction between the two |
| BOTTOM_OUT (5) | sum of car+0x32c[4] between BottomOutMin/Max (also plays sound) |
| DAM_ENGINE (7) / DAM_RADIATOR (6) | car+0x850 visible damage > 0.9 -> engine; else radiator part damaged and damage > 0.65 -> radiator (GetVisibleTotalDamage is 0 unless DAT_802f571c, set only from a drag race's pause Damage row; not ported). Other path (car+0x28 == 1, the PhysicsMover): Engine (car+0x34->+0x48) heat +0x8c over HeatPenaltyThreshold 0x803c0f58 (0.7) -> radiator at (heat - 0.7) / 0.3; blown +0x94 -> engine at 1; param 0. Ported 2026-11-29 (racescene car_fx) |
| NITRO (10) | intensity 1 while nitrous on (car+0x814). Backfire: intensity upgradeLevel/3.5 on throttle lift (car+0x818 hysteresis) and in ChangeGear 0x80025f70, when engine upgrade + 0.5 >= 2 |
| NOS_BLOWOFF (13) | nitrous on and race type < 4 |
| DRIVE_ON_FLAT_TIRE (9) | each wheel in mask car+0x854, intensity (speed*2.237 - 4.47)/22.35 |

Water terrain (types 13/14) under wheels also drives wipers and replay events.

### 6.4 Terrain effects
`TerrainEffectEmitters` (0x658 bytes = [7 effects][29 terrains] lists), ctor
0x801ab310, `InitTerrainEffectEmitters` 0x801ab66c, pointer 0x803c2028
(r13-0x6698). TerrainEffect: 0 DriveOver, 1 DriveOver2, 2 SkidSmoke, 3 TireSpew,
4 BottomOut, 5 CollisionImpact, 6 CollisionScrape. Each list =
`afxGetEmitters(hash(group))` with the group from `TerrainTypeInfoTable` 0x802c5964
(0x94 per type, {group, min, max} triples at +0x40/+0x4C/+0x58/+0x64/+0x70/+0x7C/+0x88).

`TerrainEffectEmitters::TriggerEffect(effect, terrain, intensity, pos, vel)`
0x801ab4e4: LocalWorld = identity at pos, InheritVelocity = vel,
`TriggerEmitter(-intensity, &WorldEffects, e, car 0)`.

| Terrain | DriveOver | DriveOver2 | SkidSmoke | TireSpew | BottomOut | Impact / Scrape |
|---|---|---|---|---|---|---|
| ROAD, ROAD_WET, ROAD_DRIFT, ROAD_BRIDGE | XETT_ROAD_DR [20,100] | | XETT_ROAD_SK [5,40] | XETT_ROAD_SP [2,200] | XEBO_ROAD [1,2] | |
| ROAD_SMOKE_1/2/3 | | | XEM_ROADSKBLUE / YELW / RED [5,40] | | XEBO_ROAD | |
| DIRT, GRAVEL | | XETT_DIRTRD_DR [35,100] | XETT_DIRTRD_SK [5,20] | XETT_DIRTRD_SP [1.5,10] | XEBO_DIRT | |
| ROUGH_ROAD, COBBLESTONE, STAIRS, SIDEWALK | XETT_RRCSSW_DR [15,100] | | XETT_RRCSSW_SK [5,20] | XETT_RRCSSW_SP [2,100] | XEBO_ROAD | |
| PUDDLE | XETT_PUDDLE_DRSL [3,30] | XETT_PUDDLE_DR [35,100] | XETT_PUDDLE_SK [5,20] | XETT_PUDDLE_SP [1,100] | | |
| DEEP_WATER | as PUDDLE with DEEPWATER names | | | | | |
| GRASS | | XETT_XETT_GRASS_DR (typo: never matches) | XETT_GRASS_SK | XETT_GRASS_SP [2,200] | XEBO_DIRT | XECS_GRASS [15,100] / [15,50] |
| WOOD | | | | | | XECS_WOOD_WALL [4,15] / [15,50] |
| PLASTIC / GLASS | | | | | | XECS_PLASTIC_WALL / XECS_GLASS_WALL |
| SOLID_WALL | | | | | | XECS_SOLID_WALL [10,15] / [15,50] |
| CAR | | | | | | XECI_CAR [10,15] / - |

(Min/max are the table's thresholds: mph for drive-over, slip speed for skid/spew,
force / speed for bottom-out and collisions. Other terrain types: none.)

Collisions — `Collision::AddImpulse` 0x8006cca0, only within 50 of the closest
player: Scrape (6) when the speed parameter > ScrapeMin, intensity
(s-min)/(max-min) clamped, inherit velocity = slower body's velocity. Impact (5)
when |impulse| > ImpactMinForce, intensity clamped, inherit 0.

### 6.5 Auto emitters (continuous)

| Source | Addr | Group | Behaviour |
|---|---|---|---|
| Track/global library | chunk 0x35020 | per file | added to WorldEffects. GLOBALB's 90 are all LIBRARY (templates only); a TRACKB's are State 1 ON, the auto emitters (TRACKB 1001: 65, every one ON); an emitter whose data is in neither file is skipped |
| Flaming skids | InitSkids 0x80197b20, SkidSet::AddSegment 0x80197284, ServiceFlamingSkids 0x80197e88 | XEM_TIREFIRE | copies per flaming skid segment, State ON, oriented along the skid; removed once State != ON |
| Smokeables | ctor 0x801a8e6c, ActivateAnchorEmitters 0x801aa598, Awaken 0x801aaad4, ServiceEmitters 0x801aa264 | from SmokeableInfo (+0xf8 anchor, +0xf0 awake) | anchor emitters added on impulse (ConsiderImpulse), awake emitters (ON) added once when knocked loose; matrices follow the object |
| Zone preview | PreviewComet::Init 0x8009f728, EnableEmitters 0x8009f87c | ZONE_PREVIEW | own emitters, State ON, in FrameEffects |

`KillAllActiveEffects` 0x800148c8 clears particles: World::DoSnapshot,
RaceCoordinator::CleanupAfterRace.

### 6.6 Sample data (GLOBALB.BUN)
- `XETT_RoadSk_SmkA` (XETT_ROAD_SK, tex SMOKE_CS, sheet 2x2 log2 = 4x4, 1/s, life
  4 var 0.3, speed 0.5/0.5, far 200, gravity -0.1, drag 0.2, size keys
  0.2, 1, 3, 7, colour key 0 = (150,150,175,0)).
- `XES_NOS_FlameA` (CARFX_NITRO, tex SFX_FIREB, position 10 exhaust).
- `XECS_NOSBlowL/R_SmokeA` (CARFX_NOS_BLOWOFF), `XECI_Car_SmokeA/SprksA`,
  `XECS_SolidWall_GlowA/SprksA`, `XECD_*` glass (CARFX_BREAK_*),
  `XEBO_ROAD_SprksA/FlashA/SmokeA`, plus world props (BARREL_FIREA, GASPUMPA,
  BUSHA, BILLBOARD), FE_EMITTER, ZONE_PREVIEW.

## 7. Gating and limits
- GC has no particle option: the only limits are the pools (1000 particles,
  400 groups, 600 emitters), FarClip per data, distance gates (car effects 150 from
  the player, tyre spew 40, collisions 50) and ShouldVisualEffectsBeGenerated.
- PC `Speed.exe` has the PARTICLESYSTEMS video option; the port's
  `3DS Files/source/display.h` already maps it (`GFX_PARTICLESYSTEMS`, PC 0x404110
  is PC's RenderEffects). How PC uses the flag was not traced.

## 8. Porting notes
- Alpha is halved at draw time; blend mode comes from the texture.
- Billboards are unrotated camera-facing quads; RelativeAngle/angle can be ignored.
- Use the baked ColourBasis/ExtraBasis from the file (rebuild only in an editor).
- One-shot triggers spawn at least one particle even with NumParticles 0.
- Particle t uses base Life, not the particle's own life.
