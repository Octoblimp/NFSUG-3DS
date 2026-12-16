// psychodriver -- retail's PsychoDriver (Speed.elf AI/PsychoDriver.cpp, 0x80063138..0x80069950):
// the AI's CarDriver. Each frame it steers at a point on its DriveTarget with PID loops on the
// heading error and holds a desired speed with a PID throttle / brake, writing the same Car
// control fields (steer, gear, throttle, brake, e-brake) RealDriver writes from the pad. New for
// NFSUG-3DS (TASKS.md #62).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "aiutil.h"
#include "carsim.h"
#include "drivetarget.h"

// PsychoDriver (0x228 bytes; CarDriver fields first).
typedef struct {
	CarSim* car;            // CarDriver +0x1c8
	int carClass;           // RideInfo::GetCarClass (the Pid*ScaleTables' index)
	int driverType;         // Car::GetDriverInfo +4: 1 human, 2 AI racer, 3 traffic
	// CarDriver's controls.
	int16_t steer;          // +0x1ac: 65536 to the turn, left +
	int gear;               // +0x1b0: -1 automatic (SetLowGear), 0 reverse, 1 neutral
	int unk1b4;             // +0x1b4
	float throttle;         // +0x1b8
	float ebrake;           // +0x1bc
	float brake;            // +0x1c0
	// PsychoDriver.
	float steerTo[2];       // +0x1cc
	float maxThrottle;      // +0x1d4
	float desired;          // +0x1d8: the desired speed, m/s (negative: reverse)
	float desiredTime;      // +0x1dc
	float desiredP3;        // +0x1e0
	bool speedBool;         // +0x1e4: SetDesiredSpeed's bool (false: coast)
	float ebrakeTimer;      // +0x1e8
	int fwdRev;             // +0x1f0: the forwards / reverse hysteresis
	float collTimer;        // +0x1f4: after a collision (movement index 5)
	int jstop;              // +0x1f8
	int unk1fc;             // +0x1fc
	int pending;            // +0x200: the action to perform (1..4)
	int startLine;          // +0x204
	int nitrous;            // +0x208
	float lastDesired;      // +0x20c
	AiPid steer0, steer2, steer1, throttlePid, slip;  // +0x210 / +0x214 / +0x218 / +0x21c / +0x220
	DriveTarget target;     // +0x0: CarDriver's base is the DriveTarget (SetTarget copies into it)
} PsychoDriver;

// What Drive reads from the race (TractionControlAllowed 0x80064f38).
typedef struct {
	float raceSeconds;      // seconds since the race start (TheRaceStartTick), -1 not started
	bool racing;            // Car +0x1c +0x10 == 0 (or no racing car)
	bool drag;              // a drag race (DAT_802f5730 or r13 - 0x7a54): the nitrous hold lets go
	bool physicsMover;      // Car +0x28 == 1 (a racer's PhysicsMover; a traffic car's is a TrafficMover)
	bool wallHit;           // one of the car's Collisions involves a wall, had an impulse in the last
	                        // 0.2 s and sums over 10 (Drive's CollisionBody scan, 0x80064010)
	uint32_t tick;          // the WorldTimer (r13 - 0x5508)
	uint32_t* nosStopped;   // the controller's JustStoppedNitrous stamp (AIDriver +0x4cc); NULL none
} PsychoWorld;

void pd_init(PsychoDriver* pd, CarSim* car, int carClass, int driverType);  // ctor 0x80063194
// SetDesiredSpeed 0x80063590.
void pd_set_desired_speed(PsychoDriver* pd, float speed, float time, float p3, bool b);
void pd_set_target(PsychoDriver* pd, const DriveTarget* dt);       // SetTarget 0x80064874
void pd_set_steer_to_point(PsychoDriver* pd, const float p[2]);     // 0x80069890
void pd_steer_straight_ahead(PsychoDriver* pd);                     // SteerStraightAhead 0x8004c488
void pd_enable_start_line_state(PsychoDriver* pd);                  // 0x800698bc
void pd_disable_start_line_state(PsychoDriver* pd);                 // 0x800698c8
void pd_set_low_gear(PsychoDriver* pd);                             // 0x80069904
void pd_set_jstop(PsychoDriver* pd, bool on);                       // 0x80065030
void pd_zero_steering_memory(PsychoDriver* pd);                     // 0x800638a8
void pd_clear_steering_memory(PsychoDriver* pd);                    // 0x8006398c
void pd_zero_steering_derivative_memory(PsychoDriver* pd);          // 0x800638ec
void pd_clear_steering_derivative_memory(PsychoDriver* pd);         // 0x80063930
void pd_zero_throttle_memory(PsychoDriver* pd);                     // 0x800639e8
void pd_clear_throttle_memory(PsychoDriver* pd);                    // 0x80063a14
// Drive 0x80063b50: one frame of controls.
void pd_drive(PsychoDriver* pd, const PsychoWorld* w, float dt);
// PORT: hands the controls to the car the way Car reads its CarDriver (carsim's RealDriver
// fields: steerU16, drvThr, drvBrake, drvEBrake, drvDesired).
void pd_apply(const PsychoDriver* pd);

// The DtCar view of a CarSim (Car +0x5c / +0x6c / +0x8c / +0x3d0).
void pd_car_view(const CarSim* c, DtCar* out);
