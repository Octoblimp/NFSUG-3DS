// drivecam -- the in-race chase camera: retail's DriveCameraMover (Speed.elf, the GameCube debug
// build; ctor 0x800970ec, Update 0x80097698), for the player's car. New for NFSUG-3DS; see
// drivecam.c and docs/retail_chase_camera.md.
//
// Space is retail's: metres, z up. Angles are bWare's u16 (0x10000 a turn). Matrices are bMatrix4,
// row vectors (v' = v.x R0 + v.y R1 + v.z R2 + R3), stored as m[row][col].
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "topology.h"

// The car quantities DriveCameraMover::Update reads (Car = the mover's +0x2c; CarState at Car +0x40).
typedef struct {
	float target[3];     // Car +0x4c, GetTarget: the position less *(Car +0x20) (PutFlatOnTrack)
	float pos[3];        // Car +0x5c (CarState +0x1c)
	float vel[3];        // Car +0x6c (CarState +0x2c), m/s
	float accel[3];      // Car +0x7c (CarState +0x3c), world, m/s^2
	float mat[4][4];     // Car +0x8c bMatrix4: rows forward (+0x8c), left (+0x9c), up (+0xac), +0xbc.
	                     // Row 3 must be (0, 0, 0, 1): Update transposes the matrix and multiplies
	                     // it in full, so a position there wrecks the inside views. (Retail's
	                     // users of a placed car matrix copy this one and write Car +0x4c / +0x5c
	                     // into row 3 themselves, e.g. 0x80026cd0, 0x80029d30.)
	uint16_t heading;    // Car +0x3b0 (CarState +0x370)
	int wheelsOnGround;  // Car +0x3c8 (CarState +0x388, SetWheelTouchingGround's count)
	float speed;         // Car +0x3cc (CarState +0x38c), m/s
	int driverMode;      // Car +0x3fc (CarState +0x3bc; Player::InitForRace copies Player +0x22)
	float bbMin[3];      // GetCarSpaceBoundingBox 0x80028b60: *(Car +0x3c) +0xe4
	float bbMax[3];      //                                    *(Car +0x3c) +0xf4
} DriveCamCar;

// CameraInfo (CarTypeInfo +0xb50): s32 count at +0 (split screen: +4), the POVs at +0x10
// (split screen: +0x60), 0x10 bytes each (CameraInfo::GetPov 0x80088f4c).
typedef struct {
	int16_t type;    // +0x0: 0, 1 and 4 outside (4 the high one), 2 bumper, 3 in car (dash)
	uint16_t angle;  // +0x2: the pitch down onto the car
	float fwd;       // +0x4: along the car (negative: behind)
	float height;    // +0x8
	float lat;       // +0xc
} DriveCamPov;

// DriveCameraMover (0x3a0 bytes), the members Update keeps.
typedef struct {
	const uint8_t* cameraInfo;  // Car +0xc -> CarTypeInfo +0xb50 (read in place, little-endian)
	int povType;                // +0x30
	float lookbackTarget;       // +0x34: 1 looking back (SetLookBack 0x800a55a4), else 0
	float lookback;             // +0x38: the blend towards it
	uint16_t lookbackAngle;     // +0x44: GetLookbackAngle
	uint16_t prevYaw;           // +0x48 (an int; Update reads its low half, +0x4a)
	uint16_t yawOffset;         // +0x4c (low half +0x4e)
	uint16_t carPitch;          // +0x54
	uint16_t camPitch;          // +0x58 (low half +0x5a)
	float speedAtReset;         // +0x64
	float correction;           // +0x68: yaw correction strength, [0, 1]
	TopoCoord coord;            // +0x6c: TopologyCoordinate
	bool disableLag;            // +0x32c: Player +0x28 (cPlayerSettings +8)
	float lookbackSpeed;        // +0x330: 300.9 (Player::ChangeCameraMover)
	float accelRing[20];        // +0x334: the forward acceleration samples, [0] newest
	float lag;                  // +0x384
	float lagTarget;            // +0x388
	float holdTime;             // +0x38c
	float sampleFrac;           // +0x390
	float adjustScale;          // +0x394: 1, or CamDisableAdjust 0.4
	bool noFocus;               // +0x398: the ctor's last argument (the player's: 1)
	bool useBirdsEye;           // PORT: Player::UseBirdsEye 0x80032a98 (!IsCop && Player +0x29 == 0)
	int viewMode;               // PORT: eGetCurrentViewMode (3 = split screen)
	// What Update leaves in the Camera (+0x18).
	float view[4][4];           // SetCameraMatrix's matrix: world to view (x right, y down, z ahead)
	uint16_t fov;               // Camera +0xc4: DriveCameraFovTable[type]
	float nearZ;                // Camera +0xbc
	bool carNotToRender;        // Camera +0x274 (the car when the POV is not outside)
	bool renderDash;            // Camera +0x278
	// PORT: the player's tShaker (CameraShakers[0] 0x8034d34c, 0x20 bytes; one player here).
	float shakeDir[3];          // +0x0: -(the start vector)
	bool shakeOn;               // +0x10: the envelope (ShakeAmplitudePoints) or none
	float shakeT;               // +0x14: the envelope time, 0 .. 1
	float shakeDur;             // +0x18: seconds
	float shakeFreq;            // +0x1c: the on / off flicker, per envelope time
} DriveCam;

// DriveCameraMover::__ct 0x800970ec as Player::ChangeCameraMover 0x8002bf0c makes it (lookback
// speed 300.9, disableLag Player +0x28 = 0, looking back Player +0x490 = 0, last argument 1), then
// ResetState 0x80097300. The Player defaults (cPlayerSettings::ResetToDefaults 0x80033b24): no
// birds-eye (+0x29 = 1), one view. The topology coordinate starts empty.
void drivecam_init(DriveCam* c, const uint8_t* cameraInfo /* CarTypeInfo +0xb50 */, int povType,
                   const DriveCamCar* car);
// DriveCameraMover::ResetState 0x80097300.
void drivecam_reset(DriveCam* c, const DriveCamCar* car);
// SetLookBack 0x800a55a4, then DriveCameraMover::Update 0x80097698. dt is WorldTimeElapsed.
void drivecam_update(DriveCam* c, const DriveCamCar* car, float dt, bool lookBack);

// SetPovType 0x800a559c / SetDisableLag 0x800a55cc / SetLookbackSpeed 0x800a55d4.
void drivecam_set_pov(DriveCam* c, int povType);
void drivecam_set_disable_lag(DriveCam* c, bool on);
void drivecam_set_lookback_speed(DriveCam* c, float s);

// The camera Update made (valid after the first drivecam_update), from c->view: the eye, a point
// one metre ahead, and up (minus view y).
void drivecam_eye(const DriveCam* c, float eye[3]);
void drivecam_look(const DriveCam* c, float eye[3], float at[3], float up[3]);
// Camera +0xc4, the field of view in u16 angle units (0x10000 a turn).
uint16_t drivecam_fov(const DriveCam* c);
// CameraInfo::GetPov 0x80088f4c (view mode 1): the POV of `type`, or false.
bool drivecam_get_pov(const uint8_t* cameraInfo, int type, DriveCamPov* out);

// NFSUG-3DS (#63): bATan__Fff 0x80167ddc exactly (the u16 angle of (x, y)), and the sine and
// cosine eCreateRotationX / eCreateRotationZ (0x8000df48 / 0x8000de84) build their matrices from.
uint16_t drivecam_batan(float x, float y);
void drivecam_rot_sc(uint16_t a, float* s, float* c);
