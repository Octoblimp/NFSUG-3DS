# Retail car physics (GameCube Speed.elf): RE notes for TASKS.md #61

These notes cover NFS Underground's race-time physics for the player car, as `3DS Files/source/carsim.c` ports it. The source of truth is the GameCube debug build `Gamecube Files/Speed.elf`, which has DWARF names. It was decompiled with Ghidra and checked against `tools/gc_disasm.py` / `tools/gc_data.py`. The layout follows NFSU2-3DS's `docs/retail_car_physics.md`, but every function was read again from UG1's code. Where the two games differ, UG1 wins: UG1 has no stability-control modes, no TuneBoostAndDampers / TuneWheelParams, and its own steering constants.

- **Scope:** one car, driving freely on the road surface. The not-yet list is at the end.
- **Markers in carsim.c:**
  - `PORT:` marks a choice the port makes where retail's code does not carry over as is.
  - `NFSUG-3DS:` marks a change.
  - "not yet" marks retail behaviour that is not ported.

## Units and conventions

**Units and enums**
- Units are tonnes, kN, kN·m, m, s and rad.
- Gears: 0 = R, 1 = N, 2 = first, up to numGears + 1.
- Wheels: FL, FR, RR, RL. The car frame is x forward, y left, z up.
- u16 angles run 65536 to the turn. 9.58738019e-05 rad per unit (0x80287454).
- Retail π = 3.14159012 (0x80287458); 2π = 6.28318024 (0x8028745c).
- WorldTimer ticks are 0.00025 s.

**Matrices**
- bWare matrices are row matrices: R[0] forward, R[1] left, R[2] up, each one a world vector. A car-frame vector l is Σ l_k·R_k in the world.
- `bMulMatrix(out, a, b)` computes **b·a**: it calls `eMulMatrix(out, b, a)`, which calls PSMTX44Concat.
- So RigidBody's world angular velocity is w = Rᵀ·I⁻¹·R·L, which is the physical form.

**Tables**
- `Table::GetValue` 0x8018fc7c: t = (x − min)·(n − 1)/(max − min), then fctiwz. If i < 0, d[0]; if i ≥ n − 1, d[n − 1]; otherwise a lerp.
- `Graph::GetValue` 0x8018fd78 is piecewise linear and level beyond the end points.

## Per-car data: CarPhysicsInfo (0x2b0 bytes)

rideinfo.c's `ri_build_cpi` builds this block (RideInfo::RebuildPhysicsInfo 0x8018a974) from the CarTypeInfo and its upgrades. Floats are host-endian. carsim reads:

| CPI | Contents |
|---|---|
| +0x000 | CG (bVector3) |
| +0x010 + 0x30·i | WheelInfo i: x, y, z; +0x10 radius; +0x18 int number |
| +0x0d0 + 0x20·(i/2) | TireInfo (front, rear): MaxSlip (degrees, read as radians by the slide test), MaxLoad, ForceScale, Static (+0xc), Dynamic (+0x10) |
| +0x110 | mass |
| +0x120 | inertia, 4x4 (Izz at +0x148) |
| +0x160 | Izz scale (the tensor with zDamp set) |
| +0x170 + 0x20·(i/2) | SuspensionInfo: Progression, K, bump, rebound, sway, BumpStop max, BumpStop min, MaxRender |
| +0x1b0 | DriveTrainInfo: +0 ShiftUpPoint (launch), +0x08 front FD, +0x0c rear FD, +0x10 torque split (rear share), +0x14 clutch K, +0x18 int numGears, +0x1c clutch speed, +0x20 ratios[8] by gear index |
| +0x1f0 | EngineInfo: idle, red line, max RPM, moi; torque n9 over [idle, max] at +0x200; engine braking n3 over [idle, max] at +0x248 |
| +0x260 | Aero: Cd, A1 (front), A2 (rear), downforce-load factor |
| +0x270 | Control: steering scale, brake, e-brake, brake bias |
| +0x280 / +0x284 | YawFrictionBoost p4 / p5 |
| +0x288 / +0x28c | yaw clamp (style 0) / NFS yaw clamp (style 1) |
| +0x290 | governor (mph; 0 = none) |

CarTypeInfo +0xd8 is the HP flag. It gives ×1.05 torque in `GetTorque` and ×1.03 on the governor.

**Sample: GOLF stock**
- Mass 1.33 t; inertia diagonal 0.548 / 2.105 / 2.205; CG (0.2, 0, 0.28).
- Wheels at x ±1.17 / −1.35, y ±0.74, z 0.146, r 0.317.
- Tyres: MaxSlip 12, MaxLoad 1, Static 1.7, Dynamic 1.4.
- Front suspension: Prog 5, K 40, bump 5, rebound 6.3, sway 35, stops ±0.15.
- Drivetrain: 5 gears {R −3.6, 3.78, 2.12, 1.36, 1.03, 0.84}, FD 4.24, split 0 (FWD), clutch K 0.04, clutch speed 2.
- Engine: idle 800 / red 6500 / max 7000.
- Aero: Cd 0.0004, A1 0.14, A2 0.15.
- Control: 1, 0.4, 0.5, 0.6. Yaw clamp 17.

## The frame: PhysicsMover::Move 0x80080ec8

The order within one frame, as carsim_update runs it:

1. **RealDriver::Drive** 0x800667f0 (see "Driver" below).
2. **SetBoost(1)** 0x80082a08: engine, rigid-body and aero boost = 1, aero damage = 1, wheel grip1 = 1.
3. **Calibrate** 0x80080a64:
   - rear = (W0.x − cg.x)/((W0.x − cg.x) − (W3.x − cg.x))·0.5, and front = 0.5 − rear.
   - load = m·9.8 + CPI+0x26c·GetDownforceAtSpeed(fwd).
   - Suspension::Calibrate 0x8019581c gives preload = load·front (wheels 0, 1) or load·rear (wheels 2, 3).
   - Wheel::Calibrate 0x80193cd0 gives I = 0.01. The mount is WheelInfo.pos − CG.
4. **Throttle against the brakes** (gear ≠ N only):
   - If thr ≤ brake or thr ≤ e-brake, then a thr under 0.5 drops to 0.
   - Otherwise a brake or e-brake under 0.5 drops to 0. These constants are at 0x80270250 (0.5) and 0x80270254 (0).
5. **Steering and gear request:**
   - TwoWheelAckermanSteering::SetSteering(driver u16).
   - The engine throttle is set to the driver's throttle.
   - The driver's desired gear becomes DriveTrain::SetDesiredGear(desired).
6. **Damping flags** (mode 0):
   - linDamp = angDamp = zDamp = 1.
   - zDamp = 0 when no wheel is down.
   - linDamp = 0 when racing (state 4) and either thr > 0.3 (0x80270264) or all four wheels are down with |R0.z| > 0.15 (0x80270268).
7. **Base grip** = gripBase·(style 0 ? 0.85 : 1). mph = fwd·2.237 (0x8027026c).
8. **E-brake recovery:** e-brake < 0.5 → min(1, r + dt); otherwise max(0.5, r − 20·dt). The constant 20 is at 0x80270270.
9. **Per wheel:**
   - **Brake:** when racing, or during the start-line hold for the fronts:
     - If thr ≤ 0.8 or brake ≤ 0.5 or mph ≥ 10 or the wheel is a front, brake·GetBrakeSettings 0x80080e84. That is 2(1 − bias) for the fronts and 2·bias for the rears.
     - Otherwise mph/20.
     - In any other state the brake is 0.
   - **E-brake:** e = eb·GetEBrakeSettings 0x80080eb0, which is 0 for the fronts and 1 for the rears.
     - Style 0: if e > 0.2, add 0.5.
     - Style 1: add 0.5 only if also |yaw| > 0.3 and mph < 80 (0x80270284).
   - **Rear grip:** each rear multiplies the running grip by r·(YawFrictionBoost − 1) + 1. This is cumulative over wheels 2 and 3, as retail does it.
   - grip0 = grip; damage = 0.
10. **CalcBurnout** 0x8008316c: not yet (see below).
11. **Aero inputs:** aero throttle = thr; wheels-down share = n·0.25.
12. **Yaw clamp:**
    - Style 0: CPI+0x288.
    - Style 1: CPI+0x28c, or 20 when that is 0 and yaw·L.z < 0 and |yaw| > 0.1.
    - The governor is CPI+0x290.
13. **Euler substeps:** n = int(dt/0.0044) + 1, h = dt/n. For each step:
    - ugly = h; IntegrateEuler(h); eOrthonormalizeMatrix 0x8000e3a8.
    - **Start-line lurch** (race state ≠ 4 and > 1; fields +0x60 to +0x70):
      - If now − start > len, hold = 1.
      - If driver thr ≤ 0.5: arm = 1 and hold = 1.
      - Otherwise, if armed with lurches left: len = rand(0.15) + 0.4 s, lurches − 1, hold = 0, arm = 0, start = now.
      - In any state other than racing, a set hold zeroes P after the step. The ctor sets arm 1, lurches 2, hold 1.
14. **UpdateCar** 0x800824d0, then **Car::FinishMovement** 0x80024f3c.

**YawFrictionBoost** 0x80080de4:
- base = |R0.z| + 1. In style 1, p5 is multiplied by p6, the post-collision boost, which is 0.
- If e > 0.5 (YawEBrakeThreshold) and |yaw| < 20° (YawAngleThreshold, ×0.0174532924 at 0x8027022c), return base.
- Otherwise return base + min(0.35, |yaw|·(p4 + p5)·speed/30). The constants are MaxYawBonus 0.35, HighSpeedSpeed 30, LowSpeedSpeed 0, LowSpeedYawBoost 0 and HighSpeedYawBoost 1.

### PhysicsSystem::IntegrateEuler 0x80073044

1. Take every derivative first, in component order: RigidBody, then Wheel_i with its Suspension_i for i = 0..3 (Suspension has no state), then Engine, then DriveTrain.
2. Then add h·derivative to every state.
3. Then run PhysicsMover::ComputeAuxiliaries 0x80080c58:
   - PhysicsSystem::ComputeAuxiliaries 0x800731d8: RigidBody, then Wheel_i aux followed by Suspension_i aux for each i, then Engine, then DriveTrain.
   - Then BottomOut.
   - Then ResolveForces.

### BottomOut 0x80080cac and MovementDousingAndRoofReset 0x80084884

**BottomOut**
- r = Dousing().
- If r is 0, every suspension sitting exactly at its BumpStop max gets Suspension::ApplyGroundPenaltyImpulse 0x80195f5c, and r = 1:
  - rl = Σ lpos_k R_k; vn = n·(v + w × rl).
  - If −vn ≥ 0, ApplyImpulse(n·(−vn·0.2·mass), rl).
- If r is set, ugly = 0 and the system aux runs again.
- TriggerBounce (r13−0x76cc) is 0.

**CheckDampingSuitability 0x800845ec(prev)**
- Applies only when driver thr ≤ 0.3, or gear == N, or no wheel is down. Otherwise it returns 0.
- Then, if |v| ≤ 0.7 and |w| ≤ 0.7:
  - If (|R0.z| > 0.15 or |R1.z| > 0.15) with a wheel down, return 0.
  - If IsBlinking 0x80026914, return 0.
  - If IsTouchingGround 0x8002a1d8 (a wheel down, or a ground collision) or prev == 2: return 2 when both speeds are ≤ 0.25, otherwise 1.
  - LookForSupport is 0.

**Dousing by state**
- **1:** P, L and each wheel's w are multiplied by 0.95 (0x80270480).
- **1 and 0:** the timer clears if |v| > 0.8 (0x8027047c); gravity is on; return 1 for state 1 and 0 for state 0.
- **2:** P = L = 0; wheel w = 0 when a wheel is down; gravity is off; return 1.
  - Roof check: if up.z < 0.1 (0x80270484), or this is the player and the drive wheels are off the ground, start the timer if it is unset. After more than 1 s, Car::PleaseResetMeLater.
  - Otherwise the timer clears.

**Consequence for spawning:** a car at rest that reports a wheel down is frozen in place. CarState::ResetCar 0x8006bba8 sets wheelsDown = 4, gear N and 1000 RPM. So the grid must place the car at its rest height (`carsim_rest_height`).

### ResolveForces 0x800820d8

1. Aerodynamics::ResolveForces.
2. Per suspension, Suspension::ResolveForces 0x80195de8 calls Wheel::ExchangeZForces(F, contact).
3. IterateForces.
4. Suspension::ResolveMoreForces 0x80195e40: on contact, ApplyForce(wheel F, groundPoint − pos).
5. CalcWheelieBarMoment, JumpStabilizer and MaybeForceYaw (not yet). The drag, drift and smokeshow stabilisers apply only to those race types.

**IterateForces 0x800822ac**
1. GuessClutchTorque, then GuessGroundForce(flag 0) on each wheel.
2. loc = the RB force in the car frame.
3. Five passes:
   - F = loc + Σ GetHorizontalGroundForceInCarFrame 0x80194ec8, which is rowC0·Flong + rowC1·Flat.
   - M = Σ(attach.x·Fy − attach.y·Fx); a = F.xy/m; α = M·invI[2][2].
   - Each wheel that is neither sliding nor locked gets ModifyGroundForce(a.x − α·attach.y, a.y + α·attach.x).
   - ModifyClutchTorque.
4. Finalize on each wheel, then FinalizeClutchTorque.

**CalcWheelieBarMoment 0x80083688**
- Applies when split < 0.2 (0x80270380), all 4 wheels are down, and |v| < 44.7 (0x80270394).
- If both front wheels' car-frame Fx > 0: rotate them to the world, take r = (0, 0, −cg.z), and ApplyMoment(−1.75·Σ r × F). The −1.75 is at 0x80270398.

**JumpStabilizer 0x80082aa0:** with fewer than 2 wheels down, ApplyMoment(−mass·G(|w|)·w), where G is the graph (0, 0), (0.4, 0), (2, 20).

## RigidBody

**Constructor and inertia**
- ctor 0x80190ad0: linDamp (+0x11c) = angDamp (+0x120) = 1, zDamp (+0x124) = 0, gravity (+0x12c) = 1, boost = 1.
- CalculateInertiaTensor 0x80190e20: invI = I⁻¹. The zDamp tensor is the inverse of I with Izz·CPI+0x160.

**Applying forces**

| Function | Address | Clamps |
|---|---|---|
| ApplyForce | 0x801910c0 | \|F\| at 1200; torque r × F at 100 |
| ApplyImpulse | 0x80191360 | 1000 / 10 |
| ApplyForceInFrame | 0x801912c4 | rotates the force and the arm, then ApplyForce |
| ApplyMoment | 0x80191328 | none |

**ComputeAuxiliaries 0x80192138**
- v = P/m. If |v| > VelocityClamp 200 and m > 1.8, P is scaled down.
- accelG = F/m/9.8.
- w = Rᵀ·I⁻¹·R·L, using the scaled-Izz tensor if zDamp is set. |w| is clamped at 250; damp ≥ 0.
- F and T are zeroed, then gravity is applied as ApplyForce((0, 0, −9.8m), 0) if gravity is on.

**GetDerivative 0x80191c14**
1. **Governor** (when ≠ 0):
   - lim = gov·boost + 1.9 (×1.03 with HP).
   - The hill factor from R0.z: downhill 1 + 0.1·min(−fz, 0.3)/0.3; uphill 1 − 0.1·min(fz, 0.3)/0.3.
   - If lim·factor < |v_xy|·3.6/1.61 and F·R0 > 0, the car-frame F.x is replaced by min(−5f, −0.5).
   - Constants: SpeedLimiterDownHillClip and UpHillClip 0.3, DownHillFactor 1.1, UpHillFactor 0.9, NegativeForce 5, MinNegForce −0.5.
2. **State derivatives:** dpos = v; dR_i = w × R_i (VectorStarMatrix 0x80191ad0); dP = F; dL = T.
3. **Angular damping:** if angDamp, dL −= AngularMomentumDamping(|w|)·L.
4. **Damp state:** ddamp = MotionDamping(max(|v|/4, |w|/2)) > damp ? +0.1 : −10.
5. **Linear damping:** if linDamp, dL −= 2·damp·L and dP −= 8·damp·P.
6. **Yaw clamp c** (when ≠ 0): if T.z > c, dL.z = c; if T.z < −c, dL.z = −c.

**Tables**
- AngularMomentumDamping 0x802c54f8: n6 over [0, 10] = .05 .05 .25 .7 2 5.
- MotionDampingTable 0x802c5510: n8 over [0, 1] = 1.5 1 .6 .22 .06 .03 .015 0.

## Suspension and steering

**Wheel::CheckTerrain 0x80193f70**
- Asks TopologyCoordinate::GetElevation for the surface under the mount P.
- A miss returns −10000.
- Otherwise G = (P.x, P.y, z + GetRoadNoise), where GetRoadNoise 0x8003dc44 is 0 on road and terrain 0. Then d = n·up:
  - If d < 0.001, terrain = 0 and the result is −100.
  - Otherwise n·(G − P)/d.

**Suspension::ComputeAuxiliaries 0x8019589c**

*Travel*
- x = dist + r.
- If x > BumpStop max: pen = min(x − max, 0.15), x = max, contact. Otherwise contact = (x ≥ min), and x = max(x, min).
- xdot = (x − x_prev)/ugly when ugly > 1e−4.
- lpos = attach + (0, 0, x).

*Wheel frame*
- rowC = the steering matrix (c, s, 0), (−s, c, 0) for the fronts, identity for the rears.
- cvel = v + w × (Σ lpos_k R_k).
- wrow_k = Σ_j rowC[k][j]·R_j.
- wpos = pos + Σ lpos_k R_k.

*Spring force*
- F = contact ? max(0, xdot·(xdot > 0 ? bump : rebound) + x·K·(max(0, x)·Prog + 1) + preload + sway·(x − partner.x)) : 0.
- Partners are 0↔1 and 2↔3. The partner's current x is used, so the order matters.

**TwoWheelAckermanSteering::SetSteering 0x80195590**
- th = u16·9.587e−5, wrapped to ±π.
- L = W0.x − W3.x, T = W0.y − W1.y, a = |th|, a2 = L·a/(T·a + L).
- If th ≥ 0, FL = a and FR = a2. Otherwise FL = −a2 and FR = −a.

## Wheel

**Constructor and auxiliaries**
- ctor 0x80193640: dir 1, g 0, grip0..2 = 1.
- ComputeAuxiliaries 0x80193cdc:
  - Flong, Flat, T and s are zeroed.
  - Angle wrap at ±628.318 (and 0 past ±6283.18).
  - dir 0 with w < 0, or dir 2 with w > 0, sets w = 0.
  - dir = w > 1e−5 ? 0 : (w < −1e−5 ? 2 : 1).

**ExchangeZForces 0x80193e4c**
- onGround = contact.
- On contact, groundPoint = wpos − r·n.
- If F > 0, Fz = F·max(0.3, 4·(((wrow1 × n) × wrow1)·n) − 3); otherwise Fz = 0.

**GetDerivative 0x801940b8**
- dangle = w; g = 0.5·(T − Flong·r + g).
- dw = (g − w·rolling[terrain]·0.002 − w·0.1·damage)/I.
- A locked wheel gets dw = 0.
- When not sliding and ugly > 0.001, dw −= s/(r·ugly).

**CheckForBrakeLock 0x801941a4**
- Tb = (4·brake·ctl[1] + 10·eb·ctl[2])·1.2.
- If Fp·r + |w|·0.1 < Tb: locked = (Tb > 1) and w = 0. Otherwise locked = 0.

**GetPilotFactor 0x80194234** (style 1 only): when not locked, w ≥ 0 and number > 1, the factor is 0.85 + 0.15·clamp((fwd − 13.4108)/8.94055, 0, 1). Otherwise 1.

**GuessGroundForce 0x801942cc** (BrakingTorque 4, EBrakingTorque 10, MaxStaticSlip 0.5, ZForceScale 1)
1. Each brake torque is negated when w > 0 and added to T if the wheel is unlocked.
2. vx = wrow0·cvel, vy = wrow1·cvel.
3. a = bATan(vx, vy) as radians, wrapped; if vx < 0, a += π and wrap again.
4. s = w·r − vx, stored to s and slip2. If s < −0.5 and T < 0 and the e-brake torque is 0, T is multiplied by 0.15.
5. slip = |(s, vy)|. If it is non-zero and the wheel is moving:
   - mu = Dynamic·terrain mu·grip0·grip1·grip2 (×pilot); k = Fz·mu/slip.
   - CheckForBrakeLock(|vx|·Fz·mu/|(vx, vy)|).
   - sliding = |s| > 0.5 or MaxSlip < |a| or locked.
6. **Sliding:** Flong = k·s and Flat = −k·vy. Both are divided by mu when mph < 1 and mu > 0.1.
7. **Grip:** Flong = T/r; Flat = sign·GetLateralForce(Fz, |a|), with sign = (vx > 0 ? 1 : −1)·(a > 0 ? −1 : 1).

**GetLateralForce 0x80194764** (UseNewTireForces 1)
- f = deg(|a|)·(12/MaxSlip)·0.5, where deg uses 57.2957764 (0x8028747c); u = int(f).
- L = Fz·LoadFactor 0.8/MaxLoad.
- If u < 6: lerp(LST[u](L), LST[u + 1](L), f − u)·ForceScale·2.5. Otherwise LST[6](L)·ForceScale·2.5. The 2.5 is NewCorneringScale.
- LoadSensitivityTable 0x802c556c: seven n6 tables over [0, 10]:
  - 0: all zero
  - 1: 0 1.2 2.3 3 3 2.8
  - 2: 0 1.7 3.2 4.3 5.1 5.2
  - 3: 0 1.8 3.5 4.9 5.8 6.1
  - 4: 0 1.83 3.6 5 5.96 6.4
  - 5: 0 1.86 3.7 5.1 6.13 6.7
  - 6: 0 1.9 3.8 5.2 6.3 7.1

**ModifyGroundForce 0x801948d0:** Flong += (((T − Flong·r)/I)·r − (rowC[0][0]·ax + rowC[1][0]·ay))·I/r. Retail reads the steering matrix's first column (+0xb0, +0xc0), and the port keeps it.

**FinalizeGroundForce 0x80194920**
1. If T > 0 and the wheel is unlocked, Flong is multiplied by 1.5 (TireForceEllipseRatio).
2. cap = Fz·Static·terrain cap·grip0..2 (×pilot). If |F| > cap and |F| > 0.001, scale F to the cap; otherwise undo the 1.5.
3. gripUse = min(1, |F|/cap), or 1 when cap ≤ 0.001. It is 1 when sliding or locked, and 0 off the ground.
4. If |vx| > 1, Flong −= sin(a)·Flat·0.5.
5. F = Flong·wrow0 + Flat·wrow1 + Fz·wrow2.

**TerrainTypeInfoTable 0x802c5964** (stride 0x94; +0x24 cap, +0x28 mu, +0x2c rolling)

| Terrain | cap, mu, rolling |
|---|---|
| 0–7 | 1, 1, 1 |
| 8 | .97, .957875, 1 |
| 9 | .99, .9813, 1 |
| 10 | 1, 1, 1.01 |
| 11–12 | 1, 1, 1.02 |
| 13 | .96, .9513, 1.1 |
| 14 | .96, .948, 1.5 |
| 15 | .96, .948, 1.05 |
| 16–21 | 1, 1, 1 |
| 22–24 | .99, .981, 1 |
| 25 | .99, .9813, 1 |
| 26–27 | .99, .981, 1 |
| 28 | .99, .9813, 1 |

## Engine

**ComputeAuxiliaries 0x80075e7c**
- w is clamped to [idle, max]·0.10472; ext = 0.
- Rev limiter: if there is no cut and rpm > max − 50, cut = now + RevCut[gear]. If a cut has passed, it clears.
- RevCut 0x802b6f24 = .05 .04 .055 .06 .07 .075 .075 .075.
- The turbo pressure (ComputeTurboPressure 0x800761cc) is not yet.

**Torque**
- GetEffectiveThrottle 0x80076510 = cut ? 0 : thr·mult.
- GetTorque 0x80076534 = curve(rpm)·boost (×1.05 with HP).
- GetTotalEngineTorque 0x80076598 = torque·eff − braking(rpm)·(1 − eff)·(cut and gear ≠ N ? 4 : 1). A negative total is ×0.85 in N, otherwise /2.5 in style 1.
- GetAngularAcceleration 0x8007678c = (total + ext)/moi. GetDerivative 0x800764dc is the same.

## DriveTrain

**Construction and shift points**
- ctor 0x80076a1c:
  - state 2, gear = desired = N, clutch 0.
  - CalculateShiftPoints; ChooseNewShiftModifiers; up[1] ×= Misc+0x5c; e4 = Misc+0x60.
  - MiscCarTunings 0x802c4f74 (stride 0x6c) is indexed by the split: < 0.2 → 0, > 0.8 → 2, otherwise 1. Its +0x5c = {1, 1.2, 1.1}, +0x60 = 0, +0x64 = −0.7, +0x68 = −0.9.
- CalculateShiftPoints 0x800767cc:
  - up[1] = launch·(red − idle) + idle.
  - For each gear g: from (idle + red)/2 up to the red line in steps of 50, the first rpm where T(rpm·r[g+1]/r[g])·r[g+1]/r[g] > T(rpm); otherwise red − 100.
  - down[g+1] = up[g]·r[g+1]/r[g]. The last gear's up is the red line.
- ChooseNewShiftModifiers 0x80076f34 = −100 + rand(100), for both the up and the down shift points.
- GetShiftUpRPM 0x80076e94 = min(up[g] + (optimal ? −100 : mod78), red).
- GetShiftDownRPM 0x80076f0c = down[g] + (optimal ? −100 : mod7c).

**Differential**
- GetDifferentialAngularVelocity 0x80076dd0:
  - rear (W2 + W3)/2·rFD if split ≥ 0.001; plus front (W0 + W1)/2·fFD if split ≤ 0.999; halved if both.
  - Then ×ratio[gear].
  - GetDifferentialAngularAcceleration 0x80077244 is the same over (T − Flong·r)/I.
- SetDifferentialAngularVelocity 0x8007706c, for each driven axle:
  - delta = (target − diff)/(ratio·FD).
  - Below 40 mph, or with both of the axle's wheels in the air, both wheels take mean + delta. Otherwise each wheel gets + delta.

**ApplyClutchTorque 0x80077ae0**
- Returns in N.
- +0x70 += T; engine ext −= T.
- Tg = T·ratio; rear = Tg·split·rFD; front = Tg·(1 − split)·fFD.
- Per axle, the bias b = 0.35 with both wheels down, otherwise 0.5.
  - f = W1/(W0 + W1) at the front, W2/(W2 + W3) at the rear, or 0.5 if the sum is ≤ 1e−5.
  - f < b → 0.825; f > 1 − b → 0.175.
- Unlocked wheels get W0 += front(1 − f), W1 += front·f, W2 += rear·f, W3 += rear(1 − f).

**Clutch torque**
- GuessClutchTorque 0x80077db4:
  - +0x70 = 0.
  - State 3: Apply(total engine torque).
  - States 0 and 2: sl = clamp(engW − diff, ±300); rs = (diff − engW)·9.5493.
  - k = clutchK, ×0.3 on a slip reversal past 2000 RPM. rpmSlip = rs. Apply(sl·k·clutch).
- ModifyClutchTorque 0x80077ee4 (state 3): Apply((engAcc − diffAcc)/den), with den = 1/moi + (1 − split)/W0.I·(fFD·r)²·0.5 + split/W2.I·(rFD·r)²·0.5.
- FinalizeClutchTorque 0x80078020:
  - If gear ≠ N, state 3, (thr ≤ 0.2 or slippage ≤ 0) and d = diff − engW < 0: ext += clamp(d·clutchK, ±|2·total|).
  - Then t = total + ext. If ext < total and t < 0: ext += ClutchPlay(t)·t·e4.
  - ClutchPlay graph 0x802b6f54: (−10, 1), (−7.5, .96), (−3.5, .925), (−.3, .875), (−.05, 0).

**Helpers**
- Idling 0x80078244: thr < 0.3 and diff ≤ idle·0.10472 + 1e−4.
- ClutchMatched 0x80078298: |engW − diff| ≤ 50.
- GetDriveWheelSlippage 0x80076fac: the mean slip2 of the drive wheels (IsDriveWheel: split > 0.9 → rears; ≥ 0.1 → all; otherwise fronts).

**ComputeAuxiliaries 0x800773f8** (diff = DiffW first)
- **State 1:** mult 0; gear = desired. If shifting or not idling: shifting = 0, state 2, new modifiers.
- **State 0:** mult 0. If clutch ≤ 0: clutch = 0, state 1.
- **State 2:** mult 0.7.
  - If clutch ≥ 1: clutch = 1, and state 3 when matched or in N.
  - If idling and not in N: state 0.
- **State 3:** e4 = Misc+0x60; mult 1.
  - If not in N: if thr ≤ 0.2 or slippage ≤ 0, engW += 0.04·d when d = diff − engW > 0 (UseMikesClutchPlay 1). Otherwise diff = engW and SetDifferentialAngularVelocity(engW). Then idling → state 0.
  - If gear ≠ desired: shifting = 1, state 0, and e4 = Misc+0x68 for N → first.
- The shift-bonus timer and the drag/drift arms do not apply.

**GetDerivative 0x80077a54:** dclutch = clutchSpeed·ClutchSpeed[state], with ClutchSpeed = {−3, 0, 1.5, 0}.

**SetDesiredGear 0x80078304**
- **A gear (≥ 0):** sets desired if it differs from both gear and desired.
- **−1 (automatic):**
  - In R or N, desired = first.
  - Otherwise only in state 3: up = ShiftUp(g).
    - In first: down = thr ≥ 0.2 ? 0 : idle + 100, and d13 = 0.
    - Higher gears: down = ShiftDown(g), and d13 = ShiftUp(g − 1, optimal)·r[g]/r[g − 1] − 200.
  - If below up, or in the top gear: down a gear when rpm ≤ down and rpm ≤ d13.
  - Otherwise up a gear when all four wheels are down with s < 4.
- **−2 (sport):** not yet.

## Aerodynamics::ResolveForces 0x80069a8c

1. s = |v|/boost; f = s·damage·Cd.
2. Drag: ApplyForce(v·(−f·(1 + (2 − 1)(1 − thr))), 0). The 2 is OffThrottleDragFactor (r13−0x7824).
3. up = max(R2.z, 0), or 1 when the wheels-down share ≥ 0.5. dir = v/s (or (1, 0, 0)); c = max(dir·R0, 0)⁴.
4. Downforce:
   - With no wheels down: F = s·up·c·(A1 + A2); front = F·0.40 (0x8026eca8), rear = F·0.41 (0x8026ecac).
   - Otherwise front = s·up·c·A1 and rear = s·up·c·A2. Downforce is linear in speed.
5. ApplyForceInFrame((0, 0, −front), FrontDownforceLocation) and ((0, 0, −rear), RearDownforceLocation). The locations are (1, 0, 0) and (−1, 0, 0): bss 0x80307c38 / 0x80307c48, set by the static init near 0x800755f0 from 0x8026f74c (1) and 0x8026f754 (−1).

GetDownforceAtSpeed 0x80069dcc = max(0, v)·(A1 + A2).

## UpdateCar 0x800824d0 and FinishMovement 0x80024f3c

**UpdateCar**
- vel = v; speed = |v|; fwd = v·R0; heading = bATan(R0.x, R0.y).
- target = pos − Σ cg_k R_k (CalculateGeometryPosition 0x8006c5b4).
- wheelsDown = the count of wheels on the ground; effective throttle; gear.
- Tachometer: t = engW·9.5493 and lim = −2.5/moi. If (t − prev)/dt < lim, rpm = max(prev + lim·dt, t); otherwise rpm = t.
- Render compression = x, clipped to MaxRender.

**FinishMovement**
- accel = (vel − prevVel)/dt.
- distance += |v|·dt when 0 ≤ |v| ≤ 1000.
- odometer += |pos − prevPos|; prevPos = pos.

**State setup**
- InitializeStateFromCar 0x80081fec:
  - P = L = 0; suspension x = xdot = 0; wheel angle = w = 0.
  - engW = 1000 RPM.
  - DriveTrain state 3, desired = gear, clutch 1, rpmSlip 0.
- PhysicsMover ctor 0x800803dc: e-brake recovery 1, lurch arm 1, lurches 2, lurch hold 1, gripBase 1, damping 0.

## Driver: RealDriver and PlayerSteering

RealDriver ctor 0x80066010 fields:
- +0x1ac steer u16; +0x1b0 desired gear 1; +0x1b8 thr; +0x1bc e-brake; +0x1c0 brake.
- +0x250 hold = 1; +0x258 e-brake timer.
- +0x25c mode: 0 auto, 1 manual, 2 sport, 3 manual clutch.
- +0x264 / +0x26c / +0x274 / +0x284 the pad's steer, throttle, brake and e-brake.
- +0x288 reverse flag; +0x290 steer enable.

**Drive 0x800667f0**
1. DoThrottleBrakeReverse.
2. If steering is enabled and Car distance > 2 (MinDistanceBeforeSteeringAllowed): steer = DoSteering.
3. If hold: desired = N and brake = 1.

**DoThrottleBrakeReverse 0x80066fac**
1. E-brake timer −= dt. If it is ≤ 0 or |fwd| ≤ 8.94: thrIn = the pad, timer = 0, e-brake = the pad. Otherwise e-brake = 1 and thrIn = 0.
2. Reverse flag: brakeIn > 0.6 → 1; otherwise fwd > −2 → 0.
3. Split the pedals:
   - If fwd ≤ 0.5:
     - fwd < −30, or the flag is set with fwd < −2: rev = brakeIn, brake = thrIn, fwd_t = 0.
     - Otherwise rev = brakeIn, brake = 0, fwd_t = thrIn.
   - Otherwise brake = brakeIn, rev = 0, fwd_t = thrIn.
4. revThr = min(1, 2·rev).
5. If revThr ≤ fwd_t + 0.2:
   - In N, fwd_t is rate-limited (−1.5/s, +1/s), with a 0.6 floor when thrIn > 0.6 and the tachometer reads under idle + 1000.
   - throttle = clamp(fwd_t, 0, 1).
   - If desired == 0, SetLowGear 0x800667c4 (modes 1 and 3 → first, otherwise −1).
6. Otherwise throttle = revThr and desired = 0.

**SetManualTransmission 0x8006675c:** modes 1 and 3 → desired = the current gear; otherwise −1. In manual, shift up when desired ≠ 0 and < numGears + 1; shift down when ≥ 2.

**PlayerSteering** (ctor 0x80065750)
- window1 is AverageWindow(0.55 s, 45 Hz), n 25; window2 is (0.15, 45), n 7. Last max starts at 45.
- **AverageWindow::Record 0x80190570:**
  - count = min(count + 1, n); sum += v − values[idx]; store v and t at idx.
  - While t − times[oldest] > len (at most n times): if times[oldest] > 0, remove that slot and advance oldest.
  - n fruitless passes → Reset 0x801904e0. Otherwise idx++ and avg = sum/count.

**Steering steps**
- DoSteering 0x800658e8: Record(window1, input, RealTimer); DoUndergroundSteering; lastInput = input.
- DoUndergroundSteering 0x80065984 (pad):
  - cur = u16·0.00549316 degrees (−360 when ≥ 180).
  - target = min(input·max·CPI+0x270, 45).
  - Clamp the target to cur ± speed·dt; |target| < 1 → 0.
  - u16 = (s16)(int(target·65536)/360).
- CalculateMaxSteering 0x80065adc:
  - max = Range(fwd)·((1 − pedal)·0.8·Speed(fwd) + 1)·RangeCoeff(|avg1|), with pedal = ((thr + 1) − (eb + brake)·0.5)·0.5.
  - Powerslide flag: on above 7° yaw at ≥ 13.4108 m/s; off below 5° or under 17.8811 m/s.
  - Steering the same way as the yaw keeps the last max when |avg1| ≥ 0.5.
  - Counter-steer (or the flag, or yaw past max) gives min(yaw°·YawCoeff(|input|), YawCoeff·45).
  - Cap at 45, which becomes the last max.
- CalculateSteeringSpeed 0x80065f44: Record(window2, InputSpeedCoeff(|Δinput/dt|)); then Speed(fwd)·110·avg2·InputCoeff(|avg1|).
- GetYaw 0x8006be80: 0 below 1 m/s forward; otherwise (u16)(heading − bATan(vx, vy)) in radians, −2π past π.

**Steering tables** (static init 0x80069268; forward speed in m/s)

| Table | Data | Range | Values |
|---|---|---|---|
| SteeringRangeTable | 0x802b6b84 | n10 [0, 160] | 45 23 11 5.5 4 3.1 2.9 2.9 2.9 2.9 |
| SteeringSpeedTable | 0x802b6b5c | n10 [0, 160] | 1 .92 .78 .64 .54 .48 .42 .38 .34 .32 |
| SteeringRangeCoeffTable | 0x802b6c2c | n6 [0, 1] | 1 1.1 1.2 1.25 1.35 1.45 |
| SteeringInputSpeedCoeffTable | 0x802b6bfc | n6 [0, 10] | 1 1.1 2.2 3.1 3.7 4.5 |
| SteeringInputCoeffTable | 0x802b6c14 | n6 [0, 1] | 1 1.1 1.25 1.4 1.5 1.65 |
| YawCoeffTable | 0x802b6bd4 | n5 [0, 1] | .65 .7 .74 .77 .9 |

## What the port does

**Ported** (carsim.c, a function per retail function):
- RigidBody (aux, derivative, governor, damping, yaw clamp, the force and impulse clamps).
- Wheel: aux, ExchangeZ, derivative, the brake lock, the pilot factor, Guess / Lateral / Modify / Finalize.
- Suspension: aux, CheckTerrain over the probe, the ground-penalty impulse.
- Ackerman steering.
- Engine: aux, the rev limiter, torque.
- DriveTrain: the whole automatic and manual box, the clutch, the differential.
- Aerodynamics.
- The mover: Move, IterateForces, ResolveForces, BottomOut, dousing and the roof reset, the wheelie bar, JumpStabilizer, the start-line lurch.
- UpdateCar / FinishMovement.
- RealDriver's throttle, brake, reverse and gearbox inputs; PlayerSteering's pad steering.

**PORT choices**
- bATan is atan2f converted to a u16. drivecam.c has the exact table version; the difference is a unit or two.
- bRandom is a local LCG.
- The clock is seconds, starting at 1, because AverageWindow ignores slots stamped 0.
- The first update probes the ground before the first step.
- A CheckTerrain miss keeps the last normal and terrain.
- IsTouchingGround is wheelsDown > 0 (the collision half is not yet).
- Frames longer than 0.1 s are clipped.
- `carsim_set_blinking`: the caller says whether Car::IsBlinking 0x80026914 holds (the 2 s after a reset); CheckDampingSuitability 0x800845ec then returns 0.
- `carsim_rest_height` is the spawn height.
- Releasing the grid hold is the GO: RealDriver::DisableStartLineState 0x80066720 clears +0x250 and calls the driver's SetLowGear (vtable +0x74; DragDriver 0x800699e0 forwards to its RealDriver at +0x228), so a manual box (modes 1 / 3) goes from neutral into first by itself, otherwise -1. (Until 2026-11-28 the port re-ran SetManualTransmission there, which kept neutral: a drag race, always manual, sat in neutral at the green light.)

**Resets** (`carsim_reset`, the physics half of Car::ResetCore 0x80026330)
- CarState::ResetCar, then the position, heading and speed.
- Car::PutFlatOnTrack 0x80025eac / FindFlatOnTrackPosition 0x80025b3c: each wheel mount (cpi +0x10 + i·0x30) is rotated by the heading and moved to the position, and the ground is probed under it. The vectors f = (w0−w3)+(w1−w2) and l = (w0−w1)+(w3−w2) are normalised; up = f × l; z = mean ground + (mean(radius − mount z) + cg.z) / up.z. If any wheel misses, the car stays flat at the z it was given.
- Velocity = forward · (speed + 0.1); every wheel spins at speed / radius.
- racescene.c calls it from the retail callers: Player::HandleReset 0x80032510 (with no route, the nearest TrackPath point that has topology; speed 0, a 2 s blink) and DetectWrongWay 0x80031a38 → MaybeResetToTrackPathZone 0x8002664c (type 3 zones: ResetToPosition at RollingResetSpeed 8 m/s, 0x803c0bb8; type 2: PleaseResetMeLater). The route branch (ResetToRoutePoint 0x800266f8) waits on the track routes.

**Not yet**
- Collisions and MobileTopology; IsTouchingGround's ground-collision half.
- Nitrous, the turbo pressure display, engine heat.
- Damage (wheel damage stays 0).
- The smokeshow stabiliser. (The drag and drift stabilisers are in; the drift one reads GetYawAlways 0x8006bec0.)
- CalcBurnout's burnout: gated on Car+0x24 ∈ {1, 2, 3}, which nothing traced sets for a race car. BurnoutFrictionData 0x802b7044 = (0, 1)(5, .8)(9, .9)(12.6, .833)(17.1, .72)(25, .65); BurnOutMaxSpeed 15, MaxZForce 3, FishTails 6, FishTailTime 0.5.
- Road noise on rough terrain.
- MaybeForceYaw.
- The post-collision steering reduction (graph (0, .2)(.2, .5)(.5, .7)(.7, 1)).
- The sport box (−2) and the manual clutch (mode 3).
- The catch-up SetBoost.
- Skids (MaybeMakeSkids 0x80194f98).
- The wheel controller's steering path.
- The AI drivers.

## Host test (tools/src/carsim_test.c)

The test runs the stock GOLF on race 1001's TopologyTree at forward slot 0, (1685.4, −456.4), angle 3112:

| Check | Result |
|---|---|
| Drop from 0.3 m | Settles in 0.5 s at +0.008 / +0.006 m compression (rest height 0.451) |
| Full throttle | 0–60 mph in 9.9 s; 60.6 mph after 10 s (in 3rd gear, gear index 4, at 4690 RPM). Gear index 2 (first) reaches 5903 RPM at 3 s; it shifts up between 3 and 4 s and again between 7 and 8 s |
| Braking | 60.6 mph to a stop in 2.5 s over 32 m |
| Brake held at rest | Reverse (−23 mph after 3 s) |
| Full left at 40 mph | About 100° of heading in 2 s |
| NaN check | None |

Other cars, 0–60 mph against their garage accel ratings:

| Car | 0–60 mph | Accel rating |
|---|---|---|
| SKYLINE | 4.5 s | 0.25 |
| S2000 | 6.0 s | 0.18 |
| SUPRA | 6.7 s | 0.10 |
| GOLF | 9.9 s | 0.03 |

The order matches the ratings.

The throttle run leaves the TopologyTree's road near (1792.7, −422.6). From there, the test's probe answers with a level plane at the last elevation it hit; 1727 of 12388 probes went that way. This fallback exists only in the test. The game's probe should report a miss instead.
