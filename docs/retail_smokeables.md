# Retail smokeables (TASKS.md #107)

The road signs, lamp posts, cones, barrels, boxes and benches a car can knock over. Addresses are
SpeedPS.elf (GameCube, with symbols).

## Data

Each race's TRACKB holds:

- **SmokeableInfo**, chunk `0x34026`, 0x100 bytes each, 16-aligned:

  | Offset | Field |
  |---|---|
  | +0x08 | name (e.g. `CS_STREETSIGN`) |
  | +0x20 | RigidBodyInfo: mass (tonnes), +0x30 the 4x4 inertia tensor (tonne m²) |
  | +0x80 | the hull's name hash; also the key a spawner names (FindSmokeableInfo 0x801a81c4 matches spawner +0 against it) |
  | +0x84 / +0x88 | emitter group hashes (anchor / break) |
  | +0xb0 | the CG offset from the model's origin, model frame |
  | +0xc0 | the respawn time (0: none) |
  | +0xc4 | the anchor threshold (0: loose from the start) |
  | +0xc8 | the break strength (used only with child art) |
  | +0xcc | bounciness |
  | +0xd4 | the terrain's name hash (MemoryImageLoad 0x801a7264: MatchTerrainType into +0xd0) |
  | +0xe0 | friction |

- **SmokeableSpawner**, chunk `0x34027`, 0x70 bytes each, 16-aligned:

  | Offset | Field |
  |---|---|
  | +0x00 | the info's key (its hull hash) |
  | +0x04 / +0x06 | s16 scenery section, s16 instance in it |
  | +0x08 | the model's name hash |
  | +0x0c | the VirginSmokeable (run time) |
  | +0x10 / +0x20 | the box (min, max) |
  | +0x30 | the placement, a bMatrix4 (rows; position at +0x60) |

- The hulls are GJK polytopes in `0x80034020` (chunks 0x39200 / 0x39201 / 0x39202), loaded by
  LoaderCollisionVolumes like a car's.

The spawner's scenery instance always exists in the section the spawner names; there is one
scenery group per section number. Its +8 model is among the instance's info's NameHash[0..5].

## Life cycle

1. **SpawnSmokeables 0x801a82e4**: a VirginSmokeable (ctor 0x801a8968) per spawner that has an
   info and is not dropped by FilterSmokeablePerTrack 0x801a8200. That function drops only track
   1201 reverse, models `XO_CONSTRUCSIGNA_1B_00` / `XO_PYLONA_1B_00` within 20 m of (660, 0).
   A virgin is a StaticCollisionBody of type 2 with the spawner's box. It keeps its scenery
   instance drawn (SetSceneryVisibility 0x801a8c28 clears ExcludeFlags 0x10).
   SmokeableNotifySceneryLoader 0x801a8420 hides the instance of a spawner with no virgin.
2. **ConvertToSmokeable 0x801a8c6c**, when a car's collision reaches the virgin:
   - Nothing happens if the SmokeableSlotPool (32) is full.
   - Otherwise it makes a Smokeable (ctor 0x801a8e6c):
     - type 1, with a RigidBody from info +0x20;
     - the hull from FindGJKPolytope(+0x80, CG +0xb0), else a GJKBoxPoly of ±1.5;
     - +0x144 anchor = +0xc4;
     - +0x148 = +0xc8, or 0 with no child art.
   - The lift: `elev - (z + (hullMinZ + offset.z) * n.z) + 0.05`. When it is positive, the body
     starts that much higher (+0x15c).
   - SetInitialPosition 0x801a9548 puts the CG at the placement plus offset·R.
3. **Smokeable::Move 0x801a9c98**:
   - While awake (+0x496):
     - n = int(dt / 0.01) + 1 Euler substeps, then orthonormalize;
     - ApplyWindResistance only for model hashes 0x98c6023c / 0x8ac70e76;
     - ConsiderSleeping, PositionChanged, then IsTouchingACar stamps +0x154.
   - The model is drawn at the CG minus offset·R, z minus the lift.
   - The lift falls 0.2 m/s while awake with the anchor at 0.
   - CheckTimers runs every Move.
4. **ConsiderImpulse 0x801aa5f8**, from Collision::Resolve for each body's share:
   - Awake: 1.
   - Anchor 0: Awaken, 1.
   - Otherwise mag = max(|(r + offset) × J|, |J|).
     - Under the anchor: 1, and it acts as a wall: GetMassInverse 0, zero inverse inertia,
       IsMoveable false.
     - Over it: Awaken, anchor = 0, an opposite impulse `-J·thr/mag` at the model's origin, and
       the contact's impulse is scaled by `thr/mag`.
5. **ConsiderSleeping 0x801aa8b4**: sleep when all of these hold:
   - more than 0.1 s since a car touched it;
   - a collision started more than 0.025 s ago;
   - |v| < 0.1 and |w| < 0.1.
6. **CheckTimers 0x801aa3f4**:
   - Never awakened, no witnesses, and 2 s since it was made: back to a virgin.
   - Awakened, info +0xc0 non-zero and that long since: vt+0x104, then deleted.
7. **DeleteFarAwaySmokeableCollisionBodies 0x801a7cf8**, constants 1000 / 50 / 20 / 300 / 15:
   deletes the loose ones far from the cars.

## The port

- **Packing.** `tools/track_pack.py` leaves every instance that is a spawner in any race of the
  stream out of the sections. `tools/smoke_pack.py` packs those instances and their models into
  `TRACKS/<stream>/SMOKE.BIN`. smokeable.c draws them:
  - in a race that spawns them, as virgins or loose smokeables;
  - otherwise, as plain scenery (with retail's exclude flags and the reverse flip).
- **The CwSmoke body (collworld.c).** It is a CollWorld body of type 1 that collides with the
  cars. It carries retail's virtuals and ConsiderImpulse.
- **Movement (smokeable.c).** smokeable.c moves the bodies outside the cars' step.
- **Differences from retail:**
  - The ground is the topology plane under the CG, with contact impulses per hull point; there are
    no track-polygon witnesses.
  - Conversion uses the car's position, its travel this frame and a 3 m reach.
  - Not ported: Break, emitters, wind resistance.
  - DeleteFarAway: a loose smokeable asleep 300 m from the player is dropped, and its instance
    stays hidden.
