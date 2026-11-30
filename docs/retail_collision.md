# Retail collision (CollisionVolumes, CollisionBody, GJK) -- RE notes

The source is GameCube `Gamecube Files/Speed.elf`, the debug build with symbols. The DWARF has no
layouts for the GJK or CollisionBody structs, so every offset below was read off the decompiles
(SpeedPS.elf) and the disassembly. Ported so far: `3DS Files/source/collision.h/.c`, which covers
the volumes, the polytope helpers and the car's bounding volumes (host test
`tools/src/collision_test.c`), and `3DS Files/source/collworld.h/.c`, up to four cars against the
track polygons and each other (host tests `tools/src/collision_world_test.c` and
`tools/src/cvc_test.c`; see sections 6 and 7).

Units: metres. z is up; a car model has x forward and y left. r13 = 0x803c86c0.

## 1. CollisionVolumes: the data

### On disk (PC, little-endian, native; verified across every file)

Chunk 0x80034020 is a container holding repeating triples of children:

| chunk   | payload                                                        |
|---------|----------------------------------------------------------------|
| 0x39200 | one GJKPolytope record, 0x58 bytes                             |
| 0x39201 | GJKVertex[n], 0x30 bytes each                                  |
| 0x39202 | s16 index list, the vertices' neighbours                       |

Rules for reading them:

- Each child's payload starts at `(chunk + 0x17) & ~0xF`, i.e. chunk+8 rounded up to 16. The pad
  bytes count in the chunk size.
- The loader works out the counts from the chunk sizes, not from the record:
  - numVerts = (size - pad) / 0x30
  - numIndices = (size - pad) / 2
- It takes the 2nd and 3rd chunks by position and never checks their IDs.
- The loader's switch also names 0x00034021, but no PC file has one.
- No PC file has ID-0 padding inside the container either.

Retail quirk: `LoaderCollisionVolumes__FP6bChunk` 0x8007BF90 only advances its cursor after a
0x39200 triple. Any other child, including 0x34021, makes it loop forever (0x8007BFE8). The
unloader 0x8007C334 does step over every child. The port skips unknown children, marked
`NFSUG-3DS:`.

### GJKPolytope record (0x58 bytes)

The record is used in place: the loader links the bytes in the file itself into
GJKPolytopeList, 0x803C2DC4 = r13-0x58fc.

| off  | what                                                                                        |
|------|---------------------------------------------------------------------------------------------|
| 0x00 | bTNode next/prev (the file holds 3, 3)                                                       |
| 0x08 | GetSPImpl fn ptr (the PC file holds 0x0040128a); MemoryImageLoad sets 0x8007C908              |
| 0x0c | GetPointImpl fn ptr (file 0x00402e73); MemoryImageLoad sets 0x8007C8B4                        |
| 0x10 | int type: 1 = GJKPolytope, 2 = GJKWafer, 3 = GJKBoxPoly, 4 = GJKPointPrimitive               |
| 0x14 | int numVerts                                                                                 |
| 0x18 | u32 name hash = bStringHash(name), checked true for every volume                             |
| 0x1c | char name[0x1c]                                                                              |
| 0x38 | 0                                                                                            |
| 0x3c | s16 numIndices                                                                               |
| 0x3e | u8 the CoG has been moved (0 in the file)                                                     |
| 0x40 | bVector3 the CoG it was moved by (junk in the file)                                           |
| 0x50 | s16* indices; 0x54 GJKVertex* verts (junk in the file; set by MemoryImageLoad 0x8007C778)     |

The GC loader byte-swaps these fields: +0x18, +0x3c (u16), +0x14 and +0x10. In each vertex it
swaps the u16s at +8/a/c/e and the words at +0x10..+0x18 and +0x20..+0x2c. It also swaps the u16
indices.

### GJKVertex (0x30 bytes)

| off  | what                                                                          |
|------|-------------------------------------------------------------------------------|
| 0x00 | two words (3, 3 in the file); GetSPImpl threads its open list through them     |
| 0x08 | s16 neighbour count; summed over all vertices it equals numIndices (verified)  |
| 0x0a | s16 first neighbour, as an offset into the index list                          |
| 0x0c | s16 the vertex's own index                                                     |
| 0x0e | s16 GetSPImpl's visit stamp                                                    |
| 0x10 | float x, y, z; +0x1c is 0                                                      |
| 0x20 | float, the dot product GetSPImpl caches; +0x24..+0x2c are unused               |

GetSPImpl, the GJK support point, hill-climbs through the neighbour lists using the stamps. When
that fails it falls back to a linear scan. It has only been partly read.

### Functions

- **FindGJKPolytope(hash, cog)** 0x8007C3C0: returns the first polytope on the list with that
  hash, or NULL. If `cog` is given and +0x3e is clear, it calls MoveCenterOfGravity first.
- **MoveCenterOfGravity** 0x8007C7AC subtracts `cog` from every vertex in place, stores `cog` at
  +0x40 and sets +0x3e.
- **ResetCenterOfGravity** 0x8007C838 negates +0x40, clears +0x3e, moves by +0x40, then clears
  +0x3e again.
- **Clone** 0x8007C5DC copies the vertices and indices into new arrays. It also copies the name,
  hash, cog and flag.
- **GJKPolytope ctor** 0x8007C53C.
- **GJKBoxPoly**, 0x38 bytes:
  - ctor 0x8007D5F8 sets type 3 and 8 points.
  - Init 0x8007D650 sets the centre at +0x18 = (min+max)/2 and the half extents at
    +0x28 = (max-min)/2.
  - GetPointImpl 0x8007D6AC gives corner i = centre + (±hx, ±hy, ±hz). Bits 0, 1 and 2 of i pick
    the minus sign.
- **GJKPrimitive::GetBoundingBox** 0x8007C438:
  - box: centre ± half
  - polytope: GetBoundingBox 0x8007CBBC, the min/max over its vertices
  - point: the point itself

### Where the volumes come from and what uses them

- **Each car's GEOMETRY.BIN** holds one `<CAR>_CV` hull, for example GOLF_CV with 46 vertices and
  234 indices. CIVIC has two CIVIC_CV hulls, of 50 and 46 vertices; Find returns the first.
- **TRACKB1003** holds 88 volumes:
  - ECLIPSE_CV;
  - the `ZCV_*` vehicles and moving set pieces: semi, sweeper, train, trolley, drawbridge;
  - the `CS_*` / `ZCS_*` smackables: cones, barrels, signs, gates, benches, and so on.
- **InGameB** holds CS_RoadBlock_Barrel.
- **Car bodies:** see §2.
- **World objects:** WorldObject::SetCollisionVolume 0x8017F790 handles them.
  - The name "BB" (0x80285120) means use the WorldModel's local bounding box as a GJKBoxPoly.
  - Otherwise the WorldObjectCollisionBody ctor 0x801A282C calls `FindGJKPolytope(hash, 0)`.
  - If that fails, it falls back to a box built from the constants at 0x80288570.
- **Walls and the road are not collision volumes.** They are the topology's TrackPolygons (§3).

## 2. The car's collision volume and bounding box

`Car +0x3c` is the CarCollisionBody, 0x17c bytes. Its ctor is 0x80071FE4.

1. It calls `DynamicCollisionBody(id, type 0, Car +0x518 TopologyCoordinate)`, stores the Car at
   +0x128, sets +0x1b = 1 and names itself "Car%d".
2. It looks up the hull:
   - `FindGJKPolytope(RideInfo::GetCollisionVolumeNameHash(Car +0x10), NULL)`;
   - if that fails, `FindGJKPolytope(GetDefaultCollisionVolumeNameHash(...), NULL)`;
   - if both fail, `new GJKBoxPoly(-2.217, -0.971, -0.2, 2.165, 0.971, 0.624)`, from the
     constants at 0x8026F4F0..504. The body owns it (+0x10 = 1) and it is not moved: those
     numbers are already in car space.
3. It stores the hull at +0xc. If another car has already moved it (+0x3e set) and this car's
   DriverInfo +4 is not 3 (traffic), the car works on a copy instead:
   - `new GJKPolytope`, owned;
   - Clone;
   - ResetCenterOfGravity.
4. If the hull's flag is still clear, it calls `MoveCenterOfGravity(hull, Car +0x20)`, the CG at
   CarPhysicsInfo +0x00.

   Retail quirk: traffic shares the hull without moving it, so traffic gets the CG of whichever
   car moved the hull first.
5. It finishes with BuildBoundingVolumes, then UpdatePosition.

The hash functions:

- **GetDefaultCollisionVolumeNameHash** 0x8018A634 returns
  `bStringHash("_CV", bStringHash(CarTypeInfo +0x20 base name))`, i.e. "GOLF_CV". "_CV" is at
  0x80285DD8.
- **GetCollisionVolumeNameHash** 0x8018A540 starts from the default hash, then looks for a part:
  - the BODY part (slot 5, RideInfo +0x44c[5]) if it is set and enabled (RideInfo +0x6a4[5]);
  - otherwise the WIDE_BODY part (slot 6), if it is set and enabled.

  If it finds one, it returns that part's "CV" attribute (0x80285DDC, `GetAppliedAttributeUParam`,
  with the default hash as the fallback). Both functions return 0 when the CarTypeInfo pointer is
  0.

  GLOBALB has 61 "CV" attributes (key 0x4b8). The body kits point at their own car's
  `<CAR>_CV`. The wide-body kits name `<CAR>_KITW01_CV` and `<CAR>_KITW02_CV`, but no PC file
  carries those hulls, so Find misses and the car falls back to `<CAR>_CV`. Checked for GOLF; the
  other cars follow the same pattern.

**DynamicCollisionBody::BuildBoundingVolumes** 0x800707B4 makes one pass over GetPointImpl:

- All accumulators start at 0, so the box always contains the origin, which is the CG.
- `rXY = sqrt(x²+y²)` and `r = |p|`. Retail uses frsqrte plus two Newton steps, and gives 0 when
  the square is ≤ 5e-11.
- It stores:

  | off   | value                                                                            |
  |-------|----------------------------------------------------------------------------------|
  | +0xe0 | max r                                                                            |
  | +0xe4 | (min x, min y, min z)                                                            |
  | +0xf4 | (max x, max y, max z)                                                            |
  | +0xdc | max rXY + 0.05, the half-size of the 2D broad-phase box                          |
  | +0xd8 | max z + 0.05                                                                     |
  | +0xd4 | -min z + 0.05                                                                    |
  | +0x114 | the GJKPrimitive::GetBoundingBox centre, which does not include the origin      |

**Car::GetCarSpaceBoundingBox** 0x80028B60 copies +0xe4 and +0xf4.

GOLF, stock (from `collision_test`):

- GOLF_CV raw box: (-2.167, -0.885, 0.183) .. (2.073, 0.887, 1.269).
- Stock CG, CarTypeInfo +0x110 (= CarPhysicsInfo +0) = (0.20, 0, 0.28).
- bbMin = (-2.367032, -0.884570, -0.097407)
- bbMax = (1.873306, 0.886551, 0.989313)
- Bounding volumes: below 0.147407, above 1.039313, radiusXY 2.437997, radius 2.417456.

A body upgrade changes CarPhysicsInfo +0x0, the CG x (`ri_build_cpi`), so pass the RideInfo's
CarPhysicsInfo to get that car's box.

## 3. What keeps cars off walls

The topology does. When a dynamic body looks for witnesses, CreateTrackPolygonCollisionBodies
0x80071BFC goes through its TopologyCoordinate's polygons (coord +0x64: list +0x20, count +0x2a0).
For each polygon it:

1. keeps it only if the polygon has no body yet (+0x10 == 0) and overlaps the body's 2D box
   (+0x20..+0x2c);
2. keeps it only if it passes TrackPolygonCheck 0x80071E1C, a slab test of the body's
   +0xd4 / +0xd8 / +0xdc against the polygon's plane, up to 0x30 polygons;
3. sorts the kept polygons by +0xc;
4. builds a **TrackPolygonCollisionBody** 0x80072A14 for each. This is a StaticCollisionBody of
   type 3:
   - it holds a GJKWafer (GJKWafer::Init 0x8007CD1C), the polygon extruded into a slab of
     thickness 1.0;
   - SetBBoxMinMax uses the polygon's box.

The road and the walls are therefore the same thing:

- IsWallish 0x80072E48 is |n.z| < 0.1; IsGroundish 0x80072E6C is |n.z| > 0.7.
- A track polygon's friction (0x80072E20) is 0.3 if its flags have 2 or 8. Otherwise it is
  RoadCollisionFriction = 0.6 (r13-0x77c4).
- Car bounciness is 0.1 and car friction is 0.3.

Wheels-on-road contact is not done here. It comes from the suspension's GetElevation
(topology.c). Collision only catches the hull touching polygons.

## 4. Per-frame chain

**World::DoTimestep** 0x8001F600 runs these steps in order:

1. Each car's Think, then GlobalThinkEnd.
2. For each car: DoWheelForces 0x800283E4, Drive 0x80024958 and BeginMovement 0x80024D68
   (TopologyCoordinate::SetInterestBBox, CarState::BeginTimestep).
3. SmokeableThink.
4. The movement and collision step. PredictiveCollision (0x803C0B78) is 0, so it runs
   **DoTimestepMove** 0x8001EF68 and then **DoTimestepCollisions** 0x8001F014. It never runs
   DoPredictiveCollision 0x8001F3B8.
5. FinishMovement 0x80024F3C for each car. It turns GetCollision / IsTwoCarCollision into replay
   events.
6. SpaceCadet::DoGlobalTimestep.

**DoTimestepMove** walks every CollisionBody on the list at r13-0x594c that has +0x15 (dynamic)
set and calls vtable +0x58 `Move(dt)` on it. For a car that is CarCollisionBody::Move 0x8007247C:

1. BeginMove 0x80070D9C snapshots the start state:
   - rotation at +0x74..+0xb0;
   - position at +0xb4;
   - velocity at +0xc4;
   - dt at +0x70.
2. Car::Move 0x800249B0 runs the mover's vtable +0x10 (PhysicsMover::Move 0x80080EC8), which
   integrates the rigid body.
3. UpdatePosition 0x80070CB4 sets:
   - the 2D box to pos ± +0xdc;
   - the world box centre +0x104 to R·(+0x114) + pos.

**DoTimestepCollisions**:

1. Deletes expired witnesses (HasExpired 0x8006E89C; the list is at r13-0x5944).
2. For each dynamic body with +0x1b set, runs **MaybeCreateWitnesses** 0x800717B4:
   - It does nothing unless AreCollisionsEnabled (vtable +0xa8) holds: the global at r13-0x7874
     and body +0x19 are both 0.
   - It runs CreateTrackPolygonCollisionBodies (§3).
   - It does a sweep-and-prune on x over the box-sorted body list, using the widest body at
     r13-0x7800.
   - It gives each overlapping pair a CollisionBodyWitness 0x8006E224. Type-2 bodies become
     smokeables first.
3. Runs **TestForContact** 0x8006FBB0 on every witness:
   1. It skips type-4 pairs unless the other body is type 0 or 1.
   2. It runs SetTrackPolygonThickness 0x8006F6DC, then GJKWitness::UpdateWorldMatrices
      0x8007BB9C.
   3. It runs RecalcDistance 0x8007BE04, which calls SCEA_GJKdistance 0x8007B31C.
   4. It runs IsColliding 0x8007BDEC:
      - colliding means distance ≤ 0.0001, flagged at witness +8;
      - "near" means distance ≤ 0.005, flagged at +4.
   5. When the pair is colliding:
      - It stamps the cars' +0x12c / +0x134 with the frame, for the yaw-control logic.
      - If both bodies are dynamic and neither is blinking, it creates
        **Contact** 0x8007350C(A, B, witness).
      - Otherwise it stamps +0x130.

   Contacts are kept sorted with ContactTimeSorting.
4. Resolves contacts, up to MAX_CONTACT_RESOLUTIONS = 20 (0x803C0B7C). For each, it:
   1. runs Contact::Resolve 0x80073EFC on the earliest contact;
   2. bumps the witness count at +0x24c;
   3. calls RemoveContacts for both bodies;
   4. runs Smokeable::Break 0x801AAB8C when one body is a type-1 smokeable;
   5. reruns MaybeCreateWitnesses for both bodies;
   6. retests their witnesses while the count is below MAX_CONTACTS_PER_FRAME = 2 (0x803C0B80).
5. Frees the leftover contacts.
6. Updates World +0x10's Collision list: Collision::Update 0x8006D9B4, then End 0x8006DA10. This
   list drives the sound and damage events.

## 5. What a contact does to the rigid body

**Contact ctor / FindContactTime** 0x80073554:

- It bisects 8 times for a backup time between 0 and the smaller GetMaxBackupTime 0x800759B0 of
  the two bodies.
- Interpolate 0x80070EF0 lerps from the BeginMove snapshot.
- If the bodies still overlap at full backup, Crowbar 0x800739D8 works out a separation, stored
  at +0x18.

**Contact::Resolve** 0x80073EFC:

1. SetToPhysicsMode for both bodies (vtable +0x90; for a car, Car::SetToPhysicsMode).
2. Backup(t) 0x80071448 writes the interpolated position, rotation and momentum into the
   RigidBody (+0x18 position, +0x28 rotation, +0x68 velocity × mass).
3. If a body IsMoveable, it is pushed apart by ±separation. A smokeable-wall contact keeps z.
4. SetPosition, then RecomputeAuxilliaries.
5. **CollisionImpulse** 0x80074860 (below).
6. RecomputeAuxilliaries again.
7. Move(t) for both bodies, re-simulating the time that was backed out.

**CollisionImpulse** 0x80074860 starts with FindContactPointAndNormal 0x800744D0, which gives the
point p and the normal n. Then:

- rA and rB are p minus each body's position.
- It loops:
  1. vn = (vB − vA)·n at the contact point (GetContactPointVelocity). If vn ≥ 0 it stops.
  2. e = the larger bounciness (vtable +0xe4). It is halved for a car side-on to a wall
     (IsCarSideWallContact 0x80075374).
  3. j = −(1 + e)·vn / (invMA + invMB + nᵀ(IA⁻¹(rA×n))×rA + the same for B), using
     DenominatorTerm.
  4. j has a floor of r13-0x778c (0.3) / max(invM).
  5. Each body's ConsiderImpulse (vtable +0x9c; the car's is 0x80075A08) returns a scale. The
     value −57575 means abort.
  6. Friction is μ = the larger friction (vtable +0xec):
     - It drops to 0.1 when one body is static (inverse mass 0) and the other is a car (type
       0) with friction 0.3 whose vtable +0x34 matrix has +0x28 above 0.7. That is probably the
       car being upright: the up axis's z.
     - The tangential impulse is −μj along the sliding direction, scaled down when the slide is
       slower than r13-0x7780 (1.0).
  7. In that static-vs-upright-car case, when the car's vtable +0x24 vector is longer than 30,
     the car adds a horizontal term and its lever arm is shortened. The constants are 30,
     −0.025, −0.4 and 1.75 at 0x8026F734..740. Not fully read.
  8. Collision::AddImpulse records the event for sound and damage.
  9. A smokeable-wall contact scales the z impulse by 0.25, clamped at 0 or above.
  10. ApplyImpulse (vtable +0xa4) on both bodies.

  It repeats while ConsiderImpulse scaled the impulse down: both scales non-negative and the
  smaller one not 1.

**CarCollisionBody::ApplyImpulse** 0x800726F0:

- It scales the impulse by min(1, 0.5405 / invMass), using rigid body +0x134.
- It calls RigidBody::ApplyImpulseWithScaledInverseInertiaTensor 0x80191564. The inertia scale is
  1.0 when Car +0x38 == 1, else 0.4.
- Then AddDamage 0x80072828 and AnimateCollisionReaction 0x800728C0.
- GetMassInverse caps at 0.5405, and GetInertiaTensorInverse applies the same 1.0 / 0.4 scale.

CarCollisionBody vtable (0x802DCF50), the slots read so far:

| slot  | function                |
|-------|-------------------------|
| +0x18 | GetPosition             |
| +0x40 | SetPosition             |
| +0x50 | GetMaxBackupTime        |
| +0x58 | Move                    |
| +0x60 | Backup                  |
| +0x68 | Interpolate             |
| +0x70 | RecomputeAuxilliaries   |
| +0x90 | SetToPhysicsMode        |
| +0xa0 | ApplyImpulse            |
| +0xa8 | AreCollisionsEnabled    |
| +0xc8 | IsMoveable              |
| +0xd8 | IsBlinking              |

GetPosition and GetRotation read the RigidBody's +0x18 / +0x28 when there is one, else
Car +0x5c / +0x8c.

## 6. Port status and what remains

Done, in `collision.c`:

- the loader and unloader;
- FindGJKPolytope;
- Move / Reset / Clone;
- the GJKBoxPoly;
- the GetPointImpl and GetBoundingBox functions;
- the two RideInfo hash functions;
- the volume half of the CarCollisionBody ctor;
- BuildBoundingVolumes, which gives the chase camera GetCarSpaceBoundingBox.

Done, in `collworld.c/.h` (dynamic cars against the static track polygons; host test
`tools/src/collision_world_test.c`; car against car is section 7):

1. **GJK:**
   - SCEA_GJKdistance 0x8007B31C, with SCEA_GJKsimplex::AddPoint.
   - GJKPolytope::GetSPImpl 0x8007C908 (the hill climb and the linear scan), GJKBoxPoly::GetSPImpl
     0x8007D748 and GJKWafer::GetSPImpl 0x8007D508.
   - GJKWafer::Init 0x8007CD1C.
   - GJKWitness: Initialize, UpdateWorldMatrices, RecalcDistance and IsColliding.
2. **Bodies:**
   - DynamicCollisionBody BeginMove / Interpolate / InterpolateVelocity / Backup / UpdatePosition /
     GetMaxBackupTime.
   - TrackPolygonCollisionBody (a 1 m thick wafer).
   - CreateTrackPolygonCollisionBodies and TrackPolygonCheck, over a TopologyCoordinate of the
     car's own (Car::BeginMovement's interest box).
   - MaybeCreateWitnesses and HasExpired.
3. **Witnesses and contacts:**
   - TestForContact 0x8006FBB0.
   - Contact: FindContactTime 0x80073554 (8 bisections), Crowbar 0x800739D8, FindWaferNormal,
     FindContactPointAndNormal and Resolve.
   - CollisionImpulse with DenominatorTerm and IsCarSideWallContact. Friction (0.3 car, 0.3 / 0.6
     track, 0.1 for an upright car against a wall) and bounciness (0.1, halved for a side hit)
     are as retail, as is the over-30 m/s speed bleed.
   - The Collision begin / AddImpulse sums / end after 0.3 s.
   - World::DoTimestepCollisions 0x8001F014: MAX_CONTACT_RESOLUTIONS 20, MAX_CONTACTS_PER_FRAME 2.
4. **Car side:**
   - CarCollisionBody::Move, GetMassInverse (capped at 0.540541) and ApplyImpulse (scaled for a
     car under 1.85 t, inertia scale 0.4).
   - ConsiderImpulse 0x80075A08 (1.0).
   - The RigidBody impulse (ApplyImpulseWithScaledInverseInertiaTensor 0x80191564) as
     `carsim_apply_impulse_scaled`, with the other carsim hooks at the end of `carsim.c`.

The entry points are `coll_world_multi_step` (every car in one world, section 7) and
`coll_car_world_step` (slot 0 alone; collworld.h says how racescene calls them). They do
carsim_update's work plus the collisions. With no contact a car's state is bit-identical to
carsim_update's. The witness pool holds 256 (CollisionBodyWitnessSlotPool, 0x100 slots).

Port choices:

- **DistanceSqr.** SCEA_GJKsimplexPair::DistanceSqr 0x800789C8 is not transcribed. `distance_sqr`
  is an equivalent: the closest points of the two simplices' hulls, by a small GJK over the
  differences, with an exact subset solve in double precision. In float, a long track edge
  against the car's short ones lost up to 9 mm. The test checks every distance against an
  independent support-function bound: the worst case is under 1 mm.
- **GetSPImpl's visit stamp.** Retail uses bRandom + bGetTicker; the port uses a counter.
- **Vertex +0xc.** GetSPImpl hands back the vertex's +0xc. The GOLF hull's five vertices with no
  neighbours keep 0 there, as on retail, so the warm start reads vertex 0 for them.

Not yet:

- AnimateCollisionReaction 0x800728C0.
- Collision::AddImpulse's sounds and EAXSound::CreateCollision.
- The rest of Car::Move (gear and reset bookkeeping) in the re-moves after a contact.
- The yaw-control-inducing stamp, Car +0x134.
- GetTOI and EstimateClosestPoints: not ported. The contact time comes from FindContactTime's
  bisection.
- **World objects and traffic:** WorldObjectCollisionBody, smokeables (IsWallInvolved's +0x124,
  Smokeable::Break) and traffic cars. The witness and contact code takes two body handles, so
  these become new handle kinds. (Car against car is done: section 7.)

Unverified:

- The square roots. They only affect +0xd4..+0xe0, not the box.
- CollisionImpulse's static-contact branch (§5, step 7).
- The exact meaning of a few stamps (+0x12c..+0x134).

## Wild collisions (CheckForWildCollision 0x8006d204, DampeningMode)

- **DampeningMode** (Car +0x38): 0 normal, 1 after a wild collision, 2 while the car has a
  Collision. Only the Car ctor (0), `SetDampenMode` 0x800298dc and `ResetDampenMode` 0x8002976c
  write it.
  - `SetDampenMode(1)` also clears +0x4ac and, for a human's car, stamps +0x4a8 with the
    WorldTimer.
  - `ResetDampenMode` is Car::Move's first call (so it runs in the re-moves too). "Settled" means
    the collision body has no Collisions (+0x1a) and all four wheels are down (+0x3c8).
    - Mode 1: when not settled, +0x4ac = 0. On the first settled frame, +0x4ac = now. Once it has
      been settled for 0.1 s (0x8026a474), it goes to mode 0.
    - Mode 0: any Collision puts it in mode 2.
    - Mode 2: settled puts it back in mode 0.
  - PhysicsMover::Move 0x800811b8: modes 0 and 2 turn the rigid body's damping (+0x11c / +0x120 /
    +0x124) and the aero (Aerodynamics +0x28) on; mode 1 turns them all off. With +0x28 clear,
    Aerodynamics::ResolveForces gives no force.
  - The collision impulses' inertia scale (CarCollisionBody's GetInertiaTensorInverse and
    ApplyImpulse) is 1.0 in mode 1 and 0.4 otherwise.
- **CheckForWildCollision** (from Collision::AddImpulse with its J) does this for each of the
  Collision's two bodies that is a car (+0x14 == 0). The held impulse is m = |J|, at most 50.
  - A drag race's totalling arm (m ≥ 35) is in docs/retail_car_damage.md.
  - The wild arm needs m ≥ 30, the car in mode 0, and a two-car (or car / world-object)
    Collision. Then:
    - Collision +0x10 = 1, and `SetDampenMode(1)`.
    - Let d be the hit's direction (J for the first body, −J for the second), v the car's
      direction of travel, and c = d·v.
    - **Head-on hit** (c < −0.97): a level sideways kick at the contact. It points along d's part
      across v and has size −c × m × 0.2.
    - **Upward kick point:** the contact in the car's frame, at the CG's height.
      - When c ≥ −0.97 (two cars only): its side offset × 1.19, held within 0.595 × the front
        track width (CarPhysicsInfo wheels 0 / 1, y).
      - Head-on: World::Random(100) > 49 puts the point at the other end (x × −1.1), and a side
        offset over 0.13 shrinks to 0.2 of itself.
    - **Upward kick** (0, 0, |c| × m × 0.0675) at that point, × 1.2 in a drag race, held within
      ±4.1 of that scale. Both kicks go through CarCollisionBody::ApplyImpulse, so they also
      damage the car.
    - Then the crash camera (docs/retail_car_damage.md).
- **Contact::CollisionImpulse** 0x800751a0: once its Collision has +0x10 set, each car body with
  four wheels down loses the part of its impulse arm along its up axis (Car +0xac). The contact
  then pushes level with the CG and cannot roll the car.
- Port:
  - carsim.c: `dampMode` / `dampOkT` / `dampStartT`, `carsim_set_dampen_mode` and
    `carsim_reset_dampen_mode`.
  - collworld.c: `wild_collision`, `collWild`, `car_inertia_scale`, the ResetDampenMode calls in
    the step and body_move, and `wild` for the log.
  - The random number is World::Random on the AI world's seed (CollWorld `seed`).
  - The jump camera reads mode 1 (JumpCamCar `wild`) where its notes once said "drag".

## 7. Car vs car

Retail has one World. Every car's CarCollisionBody, the track polygon bodies and the world
objects share one body list, one witness pool and one contact list, so car-vs-car needs no extra
machinery: World::DoTimestepCollisions 0x8001F014 runs the same witness, contact and impulse code
for two dynamic bodies. The two-dynamic branches it takes are:

- **Body list and witnesses.**
  - The body list (r13-0x594c) is sorted by box max x, then body id (CollisionBodyFlipFunction
    0x80070264). SetBBoxMinMax 0x8007032c keeps it sorted.
  - DoTimestepCollisions calls MaybeCreateWitnesses 0x800717B4 for every dynamic body with +0x1b
    set, in list order. MaybeCreateWitnesses walks the list, and for every body whose box overlaps
    and that has no witness yet (DoesWitnessExist 0x8006FF44, both orders) it creates a witness
    with itself as A and the other body as B. So the first car in list order owns a car pair's
    witness.
  - HasExpired 0x8006E89C keeps a witness while a Collision is live, or while the boxes overlap
    with either body in physics mode and both enabled.
- **TestForContact 0x8006FBB0.**
  - A contact is made only if (neither body is blinking) or either body is not dynamic.
    CarCollisionBody::IsBlinking 0x80075A40 is Car::IsBlinking 0x80026914 (the reset flash) or
    Car::IsPoofed; CollisionBody::IsBlinking 0x8007573C is false.
  - A contact stamps the cars' +0x12c (and +0x134 through IsYawControlInducingCollisionBody).
  - A blinking pair that is colliding stamps +0x130 instead, and the cars pass through each other.
- **The resolve loop.** After Resolve the witness's +0x24c goes up by one. Then:
  - RemoveContacts 0x80073298 runs for each dynamic body of the contact.
  - MaybeCreateWitnesses runs for each moved body.
  - Each of the moved body's witnesses with +0x24c < 2 is retested. A car pair's witness belongs
    to both moved bodies, so it is tested twice. The port keeps this.
  - MAX_CONTACT_RESOLUTIONS (20) counts across the whole world, not per car.
- **Contact::Crowbar 0x800739D8.** With two dynamic bodies the push direction is posB - posA at
  the contact time's poses, normalised. The push grows as for a track body (steps from 0.005 m,
  +0.01 a step up to 0.1, z within ±0.15, at most 20). A moves back by the whole push and B
  forward by it, so two cars part by twice the push.
- **Contact::FindContactPointAndNormal 0x800744D0.** The normal is closestB - closestA if its
  length is at least 1e-6, else posB - posA.
- **Contact::CollisionImpulse 0x80074860, two cars.**
  - Bounciness is 0.1 from both bodies. There is no side-wall halving: IsCarSideWallContact
    0x80075374 needs a wallish track body.
  - Friction is 0.3. The floor is 0.3 / max(invM).
  - The upright-car rub and the over-30 m/s bleed need invM == 0 on one side, so they never apply
    between two cars.
  - Both bodies get the impulse, -J on A and +J on B, each through CarCollisionBody::ApplyImpulse
    0x800726F0.
- **Masses.** GetMassInverse 0x800724F8 caps 1/m at 0.540541 (1.85 t). ApplyImpulse scales J by
  min(1, 0.540541 m). Between two cars lighter than 1.85 t, the impulse is solved as if both
  weighed 1.85 t, and the scaling hands each car exactly that velocity change. So equal cars keep
  momentum and bounce at e = 0.1. IsMoveable 0x80075A14 is !Car::IsMovementDoused 0x8002A178.
  ConsiderImpulse 0x80075A08 is 1.0.
- **Contact::ContactTimeSorting 0x80073478.** The time always decides: MinimumTimeDifference is
  -5.0001, so the body-type tie-break never runs.
- **DoTimestepMove 0x8001EF68** moves every dynamic body (CarCollisionBody::Move) before any
  collision is resolved. The port's coll_world_multi_step does the same: every car's
  carsim_drive_and_move, then one DoTimestepCollisions over all cars.

Port (`collworld.c/.h`):

- One CollWorld holds up to `CW_MAX_CARS` (4, PORT) cars. A car is the body handle
  `CW_CAR_HANDLE(slot)` = -1 - slot, and a track body is an index of 0 or more. Every car shares
  the track bodies and the 256-witness pool. Each car keeps its own TopologyCoordinate,
  BeginMove snapshot, stamps and stats.
- The PORT list order uses box max x, then an id: the car slot, else 4 + the track body index.
  This reproduces retail's witness order up to the ids, which retail assigns at construction.
- API:
  - `coll_world_init(w, body)`: body goes to slot 0; NULL leaves every slot empty.
  - `coll_world_set_car(w, slot, body)`
  - `coll_world_reset_car(w, slot)`: a teleport drops that car's witnesses.
  - `coll_world_reset(w)`
  - `coll_world_multi_step(w, step[CW_MAX_CARS], dt)`: each `CwCarStep` holds a sim, an input
    (NULL for AI, which skips RealDriver::Drive, as ai_move_physics does), a probe and a user.
  - `coll_car_world_step` is still there for a single car in slot 0.
- A slot with a body but no sim in the step, or no hull, is AreCollisionsEnabled false that
  frame (PORT), so its witnesses expire when its Collision ends.
- CwStats has `carHits` and `lastOther`. The world's `lastNormal` runs A to B. A car's runs away
  from the car.

Host test `tools/src/cvc_test.c` (the build line is in its header). It uses stock GOLF and S2000
on races 1001 and 1002, all in one CollWorld. The overlap check is an independent support-function
search for the hulls' signed distance after every frame:

- **Side swipe:** two cars 2.6 m apart at 20 m/s, steering into each other. Sustained contact
  (71 resolutions in 2 s), |J| up to 3.3 t·m/s, lateral velocities pushed apart. The hulls never
  overlap (least gap +3 cm).
- **Rear-end:** 25 m/s into a car rolling at 5 m/s, measured across the hit's frame.
  - GOLF: momentum 26.63 -> 26.63 m/s per unit mass, relative speed -18.53 -> +1.63 m/s
    (central e = 0.1 gives +1.85), |J| 13.7.
  - S2000: 27.78 -> 27.80 m/s.
- **Head-on:** 15 m/s each, 0.3 m off centre. Relative speed -26.4 -> +1.9 m/s, |J| 19.4, and
  the hulls stay apart. Both cars yaw and later roll past each other side by side.
- **Blinking:** the rear-end with the front car blinking gives no contact. The hulls pass through
  each other and both cars get the +0x130 stamp.
- **A car 200 m away** leaves car 0 bit-identical to `coll_car_world_step` alone.
- **AI race, 60 s:** 4 AI cars from the grid. Every ai_step runs first, then one
  coll_world_multi_step with NULL inputs.
  - 1001 GOLF: 229 car-vs-car resolutions, |J| up to 43.
  - 1002 GOLF: 100 resolutions.
  - 1001 S2000 with 3 cars: 583 resolutions.
  - No NaN, top speed under 58 m/s, top |w| under 6 rad/s, and the worst overlap after a frame is
    1 cm. Every car gets round.

Not yet for car vs car:

- AddDamage, AnimateCollisionReaction, and Collision::AddImpulse's effects, sounds,
  MiscStyleManager and rumble.
- Car::IsPoofed.
- The +0x134 yaw stamp.
- FinishMovement's replay / two-car collision events (IsTwoCarCollision 0x8006DAD8).
- Traffic and world objects.

## Collision sounds (AddImpulse 0x8006cca0, stSoundCollision)

After CheckForWildCollision, AddImpulse handles a Collision whose impulse lands near the player:
- under 50 m across (0x8026f0b8): the effects, and Collision +0x54 = bNormalize(J);
- under 100 m (GetDistanceToClosestPlayer, 0x8026f0c0): StartCollisionSample and
  PlayScrapeCollision, for any car (not only the player's);
- the player's rumble (TriggerPortRumble) has no 3DS equivalent.

stSoundCollision::Initialize 0x80147810 runs at the first sample and fixes these fields:
- +0x218: the start point (Collision +0x14).
- +0x228: the normal (+0x54).
- +0x344: the sound type (GetCollisionSoundType: 2 smokeable, 1 two cars, 0 world).
- +0x348: GetSurfaceType.
- +0x34c: the description bits (1 player, 2 smokeable, 4 wall, 8 two cars, 0x10 a car).
- +0x334: the car (the player's if involved, else the faster).
- +0x338: that car's mph (speed x 2.237).

GetSurfaceType:
- Two cars (stCarOnCarCollision 0x80149990): 0 or 1.
  - The cars' level headings are taken first.
  - If they are within 45° of each other (|cos| > 0.707), the result is 0 when each car was hit
    along its line of travel (the start point from the car, |cos| > 0.8 with its velocity).
    Otherwise it is 1.
  - Crossing cars give 0.
- The world (stWorldCollision 0x80149d10): 2 to 5.
  - A wallish normal (|n.z| ≤ 0.707) is 4 when the car moves into it at over 1.80175 m/s, else 5.
  - A floorish normal is 2 with the car's up axis under 0.1 high, 3 upright (over 0.707), else 4.

SetImpactSampleIndex picks the sample, each from a pre-incremented round robin:
- two cars: 0 → 9..11, 1 → 5..8;
- the world: 3 → 0..2, 4 → 9..11, 2 / 5 / 6 → 5..8.

stWorldCollision::ShouldBeginImpact skips two kinds of hit:
- a floorish hit with the last impact's normal (cos > 0.95) within 1 m of where the last one
  began;
- a hit within 0.8 (cos) of the normal of a live type-5 sound of the same car.

BeginImpact records LastImpactNormal / Position.

ShouldBeginMixerEnvelope needs all of these:
- the player is involved;
- the car is going 80 mph or more;
- the intensity is over 0x77;
- the type is 0 (two cars) or 4 (the world).

Car::StartForceImpact 0x80028b5c is `blr`, so AnimateCollisionReaction does nothing.

Port (racescene.c coll_sound_info, ugengine.c ugengine_collision):
- Implemented as retail.
- The impact needs an impulse sum over 1.5 (PORT: smaller wall rubs spammed voices).
- A smokeable hit by another car rolls the water barrel at the player's mph.
