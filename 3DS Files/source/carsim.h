// NFSUG-3DS: the player car's physics, ported from NFS Underground's GameCube Speed.elf (the
// debug build: DWARF names and addresses). New for NFSUG-3DS (TASKS.md #61). The file layout
// follows NFSU2-3DS carsim.c; every function was ported again from UG1's own code, and where
// the two games differ, UG1 wins. docs/retail_car_physics.md is the write-up, function by
// function, with every constant's address.
//
//   * PhysicsMover::Move (Speed.elf 0x80080ec8): Euler substeps of at most 0.0044 s over a
//     RigidBody, four Wheel + Suspension pairs, the Engine and the DriveTrain, in retail's
//     component order, with Aerodynamics, the tyre model and TwoWheelAckermanSteering.
//   * RealDriver::Drive (0x800667f0) and PlayerSteering::DoUndergroundSteering (0x80065984):
//     the pad's throttle, brake / reverse, e-brake and the speed-sensitive steering.
//   * The CarState / Car fields the race code and the chase camera read.
//   * Per-car data is the CarPhysicsInfo block (0x2b0 bytes, host-endian floats) that
//     rideinfo.c's ri_build_cpi builds from the car type and its upgrades.
//
// One car, free driving on the road surface, with nitrous (CarState's Timers and the Engine's
// NOSCurve term) and the drag races' engine heat, blow-outs, one-time nitrous kick and
// perfect-shift bonus (carsim_set_drag). Damage is cardamage.c's (CarDamage / BodyDamage).
#pragma once

#include <3ds.h>
#include <stdbool.h>

// ---- how the sim asks about the world

// What is under one point. Metres, z up.
typedef struct {
	float z;        // the surface's elevation under (p.x, p.y)
	float n[3];     // its unit normal, facing up
	int   terrain;  // eTerrainType 0..28 (1 is road); indexes TerrainTypeInfoTable
	bool  hit;      // false: nothing under the point
} CarSimGround;

// Wheel::CheckTerrain (Speed.elf 0x80193f70) asks TopologyCoordinate::GetElevation for the
// surface under the suspension mount `p`. The probe answers it (topo_get_elevation). Return
// false (or set out->hit = false) when nothing is there: retail then uses an elevation of
// -10000, so the wheel droops to its bump-stop minimum and touches nothing.
typedef bool (*CarSimProbe)(void* user, const float p[3], CarSimGround* out);

// One frame of pad input (RealDriver's JoyHandler values).
typedef struct {
	float steer;      // -1..1, left is +                     (RealDriver +0x264)
	float throttle;   // 0..1                                  (+0x26c)
	float brake;      // 0..1; also reverse from a standstill  (+0x274)
	float ebrake;     // 0..1                                  (+0x284)
	bool  shiftUp;    // pressed this frame; manual box only
	bool  shiftDown;
	bool  manual;     // false: automatic, true: manual (SetManualTransmission)
	bool  nitrous;    // NFSUG-3DS: the nitrous button held (Player::RacingJoyHandler's event 0xab)
} CarSimInput;

// ---- retail's components (carsim.c owns every field)

#define CARSIM_WINDOW_MAX 25

typedef struct {          // AverageWindow
	float value[CARSIM_WINDOW_MAX];
	float time[CARSIM_WINDOW_MAX];
	int   n, idx, oldest, count;
	float sum, avg, len;
} CarSimWindow;

typedef struct {          // Wheel (retail offsets in carsim.c)
	float pos[3], radius;   // WheelInfo
	float width;            // WheelInfo +0x14 (the skid's width, MaybeMakeSkids)
	int   number;
	float tire[5];          // TireInfo: MaxSlip, MaxLoad, ForceScale, Static, Dynamic
	float angle, w, I;
	float wrow[3][3];       // world rows: rolling direction, axle (left), up
	float wpos[3];
	float rowC[3][3];       // car-frame rows (the steering matrix)
	float cvel[3];          // contact velocity
	float sndSlip[2];
	float T;                // drive + brake torque
	int   locked, dir;
	float g;                // smoothed ground torque
	float Flong, Flat;
	float F[3];             // world force at the ground point
	float gpt[3];           // ground point
	float n[3];             // ground normal
	int   terrain;
	bool  sliding, onGround;
	float Fz, noise, s, slip2, gripUse, damage;
	float brake, ebrake;
	float grip0, grip1, grip2;
} CarSimWheel;

typedef struct {          // Suspension
	float info[8];          // Prog, K, bump, rebound, sway, BumpStop max, BumpStop min, MaxRender
	int   partner;
	float x, xdot, F;
	float preload;          // Calibrate's share of the weight
	float attach[3];        // the mount, from the CG
	float lpos[3];          // attach + (0, 0, x)
	float pen;
	bool  contact;
	float steer;            // TwoWheelAckermanSteering's angle (fronts)
} CarSimSusp;

typedef struct {
	// ---- CarPhysicsInfo, read once
	struct {
		float cg[3];
		float mass, I[3][3], izzScale;
		float launch, fdF, fdR, split, clutchK, clutchSpeed;
		int   numGears;
		float gr[8];
		float idle, red, max, moi, torque[9], braking[3];
		float cd, a1, a2, dfLoad;
		float ctl[4];        // steering, brake, ebrake, bias
		float yawP4, yawP5, yawClamp, yawClampNFS, governor;
		int   hp;            // CarTypeInfo +0xd8
	} info;

	// ---- RigidBody
	float pos[3], R[3][3], P[3], L[3], damp;
	float v[3], w[3], accelG[3], F[3], T[3];
	float invI[3][3], invIz[3][3];
	int   linDamp, angDamp, zDamp, gravity;
	float yawClamp, governor, rbBoost;
	float catchBoost;  // Car +0x400: the AI's catch-up boost (PhysicsMover::SetBoost's), 1 none
	float draft;       // Car +0x464: the draft factor (0 .. 0.9)

	CarSimWheel wheel[4];
	CarSimSusp  susp[4];

	// ---- Engine
	float engW, thr, ext, mult, engBoost, cut;
	// The turbo's pressure (Engine::ComputeTurboPressure 0x800761cc): +0xa8 the TurboTorqueCurve's
	// peak (EngineInfo +0x34, 0 without a turbo), +0xa4 the boost, +0xac the state (0 off throttle,
	// 1 building, 2 the blow-off's bounce), +0xb0 / +0xb4 / +0xb8 the bounce's start boost, its
	// clock and the last swing's turn, +0xbc the last update (s).
	float turboMax, turboBoost, turboB0, turboB4, turboB8, turboLast;
	int   turboState;

	// ---- DriveTrain
	int   dtState, gear, desired, shifting, f54;
	float clutch, diffW, rpmSlip, up[10], down[10], mod78, mod7c, e4;
	float clutchT;          // +0x70: the clutch torque applied this pass
	int   misc;            // MiscCarTunings index from the torque split
	// The shift bonus (+0x68; CheckPerfectShift 0x800787a4: -1 late, 0 early, 0.5 good, 0.85
	// great, 1 perfect) and when ComputeAuxiliaries started its torque kick (+0x64, s; 0 none).
	float shiftBonus, bonusStart;
	float psMult;          // +0xd8: PerfectShiftRangeMultipliers[the race's difficulty]

	// ---- drag races (bIsDragRace / TheRaceParameters +0x60)
	bool  drag;
	// ---- drift races (TheRaceParameters +0x64 / r13-0x7a58): the drift handling (carsim_set_drift)
	bool  drift;
	int   driftDiff;     // DAT_802f57f4, the race's difficulty (DriftStabilizer's strength)
	// Engine +0x8c the heat (0..1, 1.5 totalled), +0x90 its last update (s), +0x94 blown,
	// +0x98 when it reached 0.95 (s; 0 under).
	float heat, heatLast, heatHigh;
	int   blown;

	// ---- Aerodynamics
	float aeroBoost, aeroDamage, aeroThr, aeroWd;

	// ---- RealDriver / PlayerSteering
	float inSteer, inThr, inBrake, inEBrake;
	float drvThr, drvBrake, drvEBrake, ebTimer;
	int   drvDesired, revFlag, mode, hold;
	u16   steerU16;
	CarSimWindow win1, win2;
	int   psFlag;
	float lastMax, lastInput;

	// ---- CarState / Car
	float target[3], vel[3], prevVel[3], accel[3], prevPos[3];
	float fwd, speed, displayRpm, effThr, odometer, distance;
	float bottomOut[4];    // CarState +0x2ec: this frame's ground-penalty impulses per wheel
	u16   heading;
	int   wheelsDown;
	int   style;           // CarState +0x3bc
	int   carClass;
	float hudAngle[4];     // CarTypeInfo +0xc00, CarHudInfo +4 / +8 (2P bar) / +0xc / +0x10 (drag dial)
	// Nitrous: CarState's Timers (WorldTimer ticks, 4000 a second; 0 or 0x7fffffff unset) and
	// the Engine's flag. +0x3ac the full charge, +0x3b0 one shot, +0x3b4 what is left, +0x3b8
	// when the burn began.
	int   nosTotal, nosShot, nosLeft, nosStart;
	float nosTime;         // CarPhysicsInfo +0x2a0: the charge, s (NitrousInfo)
	int   nosShots;        // +0x2a4
	float nosTorque;       // +0x2ac: torque at the NOSCurve's 1.0
	int   engNitro;        // Engine +0x84
	float engNitroStart;   // Engine +0x88, s
	int   nowTicks;        // PORT: this frame's WorldTimer, from `clock`
	bool  nosHeld;         // PORT: the button's state last frame (RacingJoyHandler gets events)

	// ---- PhysicsMover
	float ebRecovery, gripBase, ugly;
	int   lurchHold, lurchArm, lurches;
	bool  idle;            // PORT: carsim_set_idle -- no throttle (the race's loading and intro NIS)
	float lurchStart, lurchLen;
	int   damping;         // DampingSuitability
	float douseTimer;      // 0: not running
	// Car +0x38 DampeningMode: 0 normal; 1 after a wild collision (Collision::CheckForWildCollision:
	// PhysicsMover::Move turns the damping and the aero off, the collision impulses spin the car
	// with the whole inertia); 2 while the car is in a collision.
	int   dampMode;
	float dampOkT;         // Car +0x4ac: mode 1's first frame settled (s; 0 not yet)
	float dampStartT;      // Car +0x4a8: when mode 1 began (s; retail stamps it for a human only)
	bool  resetRequest, needAux;
	bool  blinking;        // Car::IsBlinking (the reset flash), set by the caller
	bool  poofed;          // Car::IsPoofed 0x80026a08 (+0x890, BlinkBlinkPoof), set by the caller
	int   raceState;
	float clock;           // PORT: WorldTimer / RealTimer, seconds
	float yawHitAt;        // CollisionBody +0x134, the last yaw-control-inducing contact (this
	                       // clock; -1 never), set by collworld.c
	float theoTop;         // RideInfo::GetTheoreticalTopSpeed (m/s; 0 unknown), carsim_set_top_speed
	bool  racer;           // Car +0x24 in 1..3 (a human or an AI racer, not traffic): carsim_set_racer
	int   burnCount;       // CarState +0x3c4: the burnout's grip swaps left (0 none)
	float burnTimer;       // +0x3c8: to the next swap while the wheels spin
	float burnCalm;        // +0x3d0: how long no wheel has spun
	float burnScale;       // +0x3cc: the burning wheels' grip
	u32   rng;             // PORT: bRandom
	CarSimProbe probe;     // this update's ground probe and its argument
	void* probeUser;
} CarSim;

// Reads the car out of a CarPhysicsInfo block (ri_build_cpi's output) and its CarTypeInfo
// record (may be NULL; only +0xd8, the HP flag, is read). The car starts at the origin, at
// rest, in neutral, automatic box, race state 4 (racing / free drive), not held.
void carsim_init(CarSim* c, const u8 cpi[0x2b0], const u8* cti);

// Puts the car's CG at `pos`, at rest, facing `angle` (65536 to the turn; forward is
// (cos, sin) of angle * 2pi / 65536). The next carsim_update probes the ground first.
// Place it at its rest height (below): CheckDampingSuitability holds a car at rest that reports
// its wheels down (CarState::ResetCar says all four), so a car placed in the air hangs there,
// as retail's would.
void carsim_place(CarSim* c, const float pos[3], u16 angle);

// Car::ResetCore 0x80026330's physics: the car's CG at `pos` (x, y; z is worked out from the
// four wheels' ground when all of them have some: Car::PutFlatOnTrack 0x80025eac), facing
// `angle`, moving forward at `speed` m/s, every component reset. Used by the resets
// (ResetToPosition / ResetToRoutePoint).
void carsim_reset(CarSim* c, const float pos[3], u16 angle, float speed, CarSimProbe probe, void* user);

// PORT: the CG's height over flat road with every spring at its preload (travel 0): the mean
// of radius - (mount z - CG z) over the wheels. The grid places the CG at the road's elevation
// plus this.
float carsim_rest_height(const CarSim* c);

// One frame: RealDriver::Drive, then PhysicsMover::Move over `dt` seconds, then the
// Car::FinishMovement bookkeeping (acceleration, odometer).
void carsim_update(CarSim* c, const CarSimInput* in, CarSimProbe probe, void* user, float dt);

// CarState +0x3bc, the handling option: 0 (retail's default) or 1.
void carsim_set_driving_style(CarSim* c, int style);
// Car +0x400 (AICarController::DecideBoostFactor 0x8004c534): PhysicsMover::SetBoost 0x80082a08
// applies it at each move (CatchupPhysicsBoostEnabled 0x803c1024 is 1).
void carsim_set_boost(CarSim* c, float boost);
// Car::CalculateDraftFactor(Car*) 0x80024684: what one car (at `pos`, moving at `vel`) gives a
// car at `self` (0 .. 1, the tDraftFalloff table).
float carsim_draft_from(const float self[3], const float pos[3], const float vel[3]);
// Car +0x464 (Car::Think 0x8002491c: CalculateDraftFactor 0x80024864, the sum over the World's
// other cars, at most 0.9). PhysicsMover::SetBoost 0x80082a08 takes the drag (Aerodynamics +0xc)
// down to 1 - it.
void carsim_set_draft(CarSim* c, float draft);
// RideInfo::GetCarClass (ri_build_cpi's perfClass), clamped to 0..3.
void carsim_set_car_class(CarSim* c, int carClass);
// pCurrentRace's state: 4 racing (the default), 2..3 the countdown (the mover's start-line
// lurch hold), 0..1 before it (held still).
void carsim_set_race_state(CarSim* c, int state);
// PORT: no throttle while on (the race's loading state and intro NIS, before the countdown: no
// revving before the NIS, #104).
void carsim_set_idle(CarSim* c, bool idle);
// RealDriver +0x250: while set the driver asks for neutral and full brake (the grid).
void carsim_set_hold(CarSim* c, bool hold);
// Car::IsBlinking 0x80026914 for this frame (StartBlinking's flash after a reset): such a car is
// never damped (CheckDampingSuitability 0x800845ec).
void carsim_set_blinking(CarSim* c, bool blinking);

void  carsim_position(const CarSim* c, float out[3]);    // CarState +0x1c (Car +0x5c)
void  carsim_target(const CarSim* c, float out[3]);      // Car +0x4c: position less R * CG
void  carsim_velocity(const CarSim* c, float out[3]);    // Car +0x6c, m/s
void  carsim_accel(const CarSim* c, float out[3]);       // Car +0x7c, world, m/s^2
// bWare rows: out[0] forward, out[1] left, out[2] up, in world space.
void  carsim_rotation(const CarSim* c, float out[3][3]);
// Car +0x8c as a bMatrix4: the rows above, row 3 (0, 0, 0, 1).
void  carsim_matrix4(const CarSim* c, float out[4][4]);
u16   carsim_heading(const CarSim* c);                   // Car +0x3b0
int   carsim_wheels_on_ground(const CarSim* c);          // Car +0x3c8, 0..4
float carsim_odometer(const CarSim* c);                  // Car +0x3b8, m
float carsim_distance(const CarSim* c);                  // Car +0x3b4, m (forward speed x dt)
void carsim_set_top_speed(CarSim* c, float theoTop);   // RideInfo::GetTheoreticalTopSpeed
void carsim_set_racer(CarSim* c, bool racer);           // Car +0x24 in 1..3 (CalcBurnout)
int  carsim_burnout(const CarSim* c);                   // CarState +0x3c4
float carsim_speed(const CarSim* c);                     // |velocity| (Car +0x3d0), m/s
float carsim_forward_speed(const CarSim* c);             // velocity . forward (Car +0x3cc)
float carsim_rpm(const CarSim* c);
// Car::GetTurboBoost 0x80029c1c: the engine's boost (Engine +0xa4); *has (may be NULL) is whether
// the car has a turbo (Engine +0xa8 above 0).
float carsim_turbo_boost(const CarSim* c, bool* has);                       // the tachometer's (CarState +0x39c)
float carsim_yaw_always(const CarSim* c);                 // CarState::GetYawAlways 0x8006bec0 (radians)
bool  carsim_clutch_engaged(const CarSim* c);           // Car +0x3a4: DriveTrain +0x44 == 3
int   carsim_gear(const CarSim* c);                      // 0 R, 1 N, 2 first, ... (Car +0x3d4)
float carsim_bottom_out(const CarSim* c);                // CarState +0x2ec[0..3] summed (this frame)
int   carsim_clutch_state(const CarSim* c);              // CarState +0x394 (DriveTrain +0x3c, 0..3)
float carsim_rev_range(const CarSim* c);                 // CarPhysicsInfo +0x1f8 - +0x1f0 (rpm)
float carsim_shift_bonus(const CarSim* c);               // Car::GetShiftBonus
// ---- drag races
// TheRaceParameters +0x60 (bIsDragRace) for this car's race, and DriveTrain +0xd8 from the race's
// difficulty (PhysicsMover::__ct 0x80080728: PerfectShiftRangeMultipliers[cRaceOptions +0x14]).
void  carsim_set_drag(CarSim* c, bool drag, int difficulty);
// A drift race's handling (TheRaceParameters +0x64, not in a drag race): DriftYawCoeffTable steering,
// the e-brake's clutch kick (RealDriver::Drive, DriveTrain +0x74), no 0.85 grip cut or rear
// YawFrictionBoost (PhysicsMover::Move), no wheelie bar, and DriftStabilizer (ResolveForces).
void  carsim_set_drift(CarSim* c, bool drift, int difficulty);
float carsim_engine_heat(const CarSim* c);               // Car::GetEngineHeat (Engine +0x8c)
bool  carsim_engine_blown(const CarSim* c);              // Car::IsEngineBlown (Engine +0x94)
// CheckForWildCollision 0x8006d204's drag arm: the car is totalled (Car +0x85c, by the caller)
// and the engine's heat goes to 1.5 (DAT_8026f0e8).
void  carsim_total(CarSim* c);
// Car::GetOptimalShiftUpRPM 0x80029ab8 (DriveTrain +0x80 + gear x 4) and
// DriveTrain::GetPerfectShiftRange 0x8007877c (PerfectShiftMaxRPMDiff[class][gear] x +0xd8).
float carsim_optimal_shift_up(const CarSim* c, int gear);
float carsim_perfect_shift_range(const CarSim* c, int gear);
bool  carsim_is_shifting(const CarSim* c);               // Car::IsShifting 0x80029b18 (DriveTrain +0x48)
float carsim_wheel_spin(const CarSim* c, int i);         // rad
float carsim_wheel_compression(const CarSim* c, int i);  // m, up is +
float carsim_wheel_steer(const CarSim* c, int i);        // rad, left is +
u16   carsim_steer_angle(const CarSim* c);               // RealDriver +0x1ac (CarState +0x372)
bool  carsim_reset_requested(const CarSim* c);           // PleaseResetMeLater was called
bool  carsim_is_drive_wheel(const CarSim* c, int i);     // Car::IsDriveWheel (the torque split)
float carsim_wheel_slip(const CarSim* c, int i);         // Car +0x370 + i x 8: the sliding slip
float carsim_wheel_slip_lat(const CarSim* c, int i);     // Car +0x374 + i x 8: its sideways part
// NFSUG-3DS (Cars): what Wheel::MaybeMakeSkids 0x80194f98 reads of wheel i.
typedef struct {
	bool  sliding, onGround;  // Wheel +0x154 / +0x155
	float Fz, gripUse;        // +0x158 / +0x168
	float cvel[3];            // +0xf0 the contact's velocity (world)
	float axle[3];            // +0x70's row 1 (world)
	float gpt[3];             // +0xa0 the ground point
	int   terrain;            // +0x150
	float width;              // +0x14 -> WheelInfo +0x14
} CarSimSkidIn;
void  carsim_wheel_skid_in(const CarSim* c, int i, CarSimSkidIn* out);
float carsim_yaw(const CarSim* c);                       // CarState::GetYaw 0x8006be80, rad
bool  carsim_nitro_flag(const CarSim* c);               // Car::GetNitroFlag: Engine +0x84 set
// DriveTrain::GetShiftDownRPM 0x80076f0c / GetShiftUpRPM 0x80076e94 for `gear` (not optimal).
void  carsim_shift_rpms(const CarSim* c, int gear, float* down, float* up);

// ---- nitrous (CarState 0x8006c634..0x8006c8fc) ----
bool  carsim_nitrous_on(CarSim* c);         // CarState::IsNitrousOn (stops a spent burn)
bool  carsim_nitrous_available(const CarSim* c);  // CarState::IsNitrousAvailable
bool  carsim_start_nitrous(CarSim* c);      // CarState::StartNitrous; the AI's way in
void  carsim_stop_nitrous(CarSim* c);       // CarState::StopNitrous (also SetFinishedRacing's)
// The NitrousGauge's reads: CarState +0x3ac, +0x3b4, +0x3b8 and the car's WorldTimer now.
void  carsim_nitrous_timers(const CarSim* c, int* total, int* left, int* start, int* now);

// ---- NFSUG-3DS: for the car-vs-world collisions (collworld.h's coll_car_world_step) ----------
// carsim_update == carsim_drive_and_move + carsim_finish_movement; collworld runs the
// collisions between the two.
// `in` NULL skips RealDriver::Drive (an AI car: PsychoDriver::Drive set the controls).
void  carsim_drive_and_move(CarSim* c, const CarSimInput* in, CarSimProbe probe, void* user, float dt);
void  carsim_finish_movement(CarSim* c, float dt);          // Car::FinishMovement 0x80024f3c
void  carsim_move_physics(CarSim* c, float dt);             // PhysicsMover::Move 0x80080ec8 only
// DynamicCollisionBody::Backup 0x80071448's write: position, rotation rows, P = v * mass.
void  carsim_set_state(CarSim* c, const float pos[3], const float R[3][3], const float v[3]);
void  carsim_set_position(CarSim* c, const float pos[3]);   // RigidBody +0x18
// NFSUG-3DS (#96c): a remote racer's car pulled toward its owner's state -- the CG `pos`, the
// forward / up rows `k` of the way (0..1), the world velocity and angular velocity `kv` of the way.
void  carsim_net_pull(CarSim* c, const float pos[3], const float fwd[3], const float up[3], const float vel[3],
                      const float w[3], float k, float kv);
void  carsim_recompute_auxiliaries(CarSim* c);              // PhysicsMover::ComputeAuxiliaries
// RigidBody::ApplyImpulseWithScaledInverseInertiaTensor 0x80191564 (world J, arm r from the CG).
void  carsim_apply_impulse_scaled(CarSim* c, const float j[3], const float r[3], float scale);
float carsim_mass(const CarSim* c);                         // tonnes
void  carsim_inverse_inertia(const CarSim* c, float out[3][3]);  // body frame (zDamp: Izz scaled)
void  carsim_rb_velocity(const CarSim* c, float out[3]);    // the rigid body's v (P / mass)
void  carsim_angular_velocity(const CarSim* c, float out[3]);    // the rigid body's w, world
bool  carsim_movement_doused(const CarSim* c);              // Car::IsMovementDoused 0x8002a178
// Car::SetDampenMode 0x800298dc (mode 1: +0x4ac to 0, +0x4a8 now).
void  carsim_set_dampen_mode(CarSim* c, int mode);
// Car::ResetDampenMode 0x8002976c, Car::Move's first call. `collisions`: the car's collision
// body's Collisions (CollisionBody +0x1a).
void  carsim_reset_dampen_mode(CarSim* c, int collisions);
