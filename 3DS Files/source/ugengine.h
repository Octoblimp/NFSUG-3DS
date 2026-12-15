/* NFSUG-3DS ugengine.h -- new for UG1 (TASKS.md #75): the player car's engine sound.
 *
 * Retail (GC Speed.elf): EAXTunerCar (0x8013a568..0x80142ca8). Initialize 0x8013aaf4 picks the
 * car's sound class (gncarclassmap 0x802bed50 [GetAemsCarIndex 0x80134384 (CarTypeInfo +0xc50)])
 * and its engine upgrade level (the upgrade spec's engine path); InitializeEngine 0x8013f348
 * makes a PLAYER_CAR Csis instance, which the two banks of PC SOUND/CAR_<class>/ENG_UG_<level>
 * (C<class>U<level>_M0_ENG_MB, _EXH_MB: four RPM loops each) answer; every frame SetEngineVol
 * 0x801424b4 sends it the RPM, the load, the engine and exhaust volumes (UpdateEngineVol
 * 0x8013f4bc: CarTypeInfo +0x9c0 + level x 100's levels, crossfaded on the car's angle to the
 * listener, RotationUpdate 0x80142734), the azimuth and the pitch offset. The banks are the PC's,
 * converted by tools/abk3ds.py; aems.c runs them.
 */
#pragma once
#include <3ds.h>
#include <stdbool.h>

// Loads the banks of car type `cti` (GLOBALB's CarTypeInfo record, read in place) with upgrade
// spec `spec` (PhysicsUpgradeSpecification, 0x58 bytes; NULL = stock) and starts its engine
// idling. `gain` scales its bus share (1 in a race). The engine already running for the same
// class and level is kept. False when the banks are missing (no sound, nothing else changes).
bool ugengine_start(const char* gameDir, const u8* cti, const u8* spec, float gain);

// Stops the engine and frees its banks (the memory rule: every load frees what it does not use).
void ugengine_stop(void);

bool ugengine_running(void);

// This frame's state: the tachometer's RPM, the CarPhysicsInfo's maximum RPM (+0x1f8, what
// EAXTunerCar divides by), the throttle 0..1 (EAXTunerCar's +0x1efc, the load), and the angle
// of the car's heading from the listener's line to it (EA u16; 0 = the listener right behind).
void ugengine_set(float rpm, float maxRpm, float throttle, u16 relAngle);
// The drive camera's POV type (DriveCamPov.type; 2 = bumper), for RotationUpdate.
void ugengine_set_pov(int povType);

// Sends the member data and runs aems.c's ticks for `dt` seconds. Call once a frame.
void ugengine_update(float dt);

// The front end's car sounds (EAXFrontEnd's FEDriveOn, FE_MB): `cti` the car on show in the garage
// (NULL = none; PORT: its idle starts as the garage opens). Runs the audio ticks: call every FE frame.
void ugengine_fe(const char* gameDir, const u8* cti, float dt);
// GarageMainScreen's TriggerDriveOn (`on`: the new car of CarType `carType` idles and drives on)
// and TriggerDriveOff (the shown car's idle ends, it drives off).
void ugengine_fe_drive(const char* gameDir, bool on, int carType);
// EAXFrontEnd::Play 0x80136e40 (EAXSound::PlayUISoundFX 0x80130fb0's triggers 0x12..0x52): FE_MB's
// PlayFrontEndSample_loop (0x12..0x26, kept until the next) or PlayFrontEndSample (one-shot).
void ugengine_fe_ui(const char* gameDir, int trigger);
// Frees FE_MB (a race's load does it itself).
void ugengine_fe_free(void);

// The race's effects (EAXTunerCar's shifting, nitrous, turbo and skids) for the car the engine
// started with: loads their banks (freed by ugengine_stop). `drift` picks the drift skids.
void ugengine_fx_start(const char* gameDir, const u8* cti, const u8* spec, int turboLetter, bool drift);
// This frame's car for them: the gear (0 R, 1 N, 2 first ...), the nitrous flag, the speed (m/s),
// the yaw (CarState::GetYaw, rad) and each wheel's sliding slip (FL FR RR RL; along, across).
void ugengine_fx_set(int gear, bool nitro, float speed, float yaw, const float slip[4][2]);
// EAXTires::GetTireParameters: each wheel's traction use (Wheel +0x168), on-ground and terrain, the
// car-frame unit velocity (forward, left) and max(e-brake, brake) (CarDriver +0x1bc / +0x1c0).
void ugengine_fx_tires(const float grip[4], const bool ground[4], const int terrain[4], const float vloc[2],
                       float pedal);

// The race's world sounds (EAXRoadNoise, EAXS_WindNoise, EAXCollision, EAXAITunerCar): loads
// IG_GLOBAL's road / wind / impact / scrape / ENV banks and the track's sound objects / spheres
// (race track id, reverse direction; freed by ugengine_stop). After ugengine_start and trackworld_load.
void ugengine_world_start(const char* gameDir, int track, bool reverse, bool drift);
// This frame's listener (the camera's eye), the player's car (position, heading) and its wheels'
// terrain (eTerrainType) and ground contact, FL FR RR RL. The speed and slips are fx_set's.
void ugengine_world_set(const float eye[3], const float carPos[3], const float carVel[3], u16 heading,
                        const int terrain[4], const bool ground[4]);
// Traffic car `slot` (0..7) this frame (EAXTrafficCar: its horn and drive-by): its CarType,
// position and velocity (m/s). A slot not set in a frame goes quiet.
void ugengine_traffic_set(int slot, int carType, const float pos[3], const float vel[3]);
// What stSoundCollision::Initialize 0x80147810 takes from the Collision and its cars.
typedef struct {
	bool carHit;          // GetCollisionSoundType 1: two cars (stCarOnCarCollision), else the world
	int type;             // GetSurfaceType: 0 / 1 for two cars, 2..5 for the world (+0x348)
	bool player;          // GetCollisionObjectsDescription bit 0: IsPlayerInvolved
	int car;              // +0x334: the car it is about (a CollWorld slot), -1 none
	float mph;            // +0x338: that car's speed x 2.237
	float normal[3];      // Collision +0x54 now (the last impulse's direction)
} UgCollInfo;
// A live Collision this frame within AddImpulse's range of the player (call each frame it lasts):
// its witness and start (together, which Collision), +0x48 impulse sum, +0x34 scrape speed (m/s),
// +0x24 point, and the above (read on its first report, but normal every frame).
void ugengine_collision(int witness, float start, float impulseSum, float scrape, const float point[3],
                        const UgCollInfo* info);
// The same for a Collision of the player's car with a Smokeable (GetCollisionSoundType 2:
// stSmokableCollision, IMPACT_SMOKABLE, no scrape): `dv` its impulse sum x the smokeable's
// GetMassInverse, `smoke` its CollWorld slot, `category` its SmokeableCategory, `awake` whether it
// is loose, `rolled` its once-only WATER_DRUM roll flag.
void ugengine_collision_smoke(int witness, float start, float dv, const float point[3], int smoke, int category,
                              bool awake, bool* rolled, bool player);
// TrolleySoundObject::Update for the running trolleys (worldobj_sounding "TrolleySoundObject"):
// their positions and velocities, and the racers' positions (the bell's cars), each frame.
void ugengine_trolleys(int n, const float pos[][3], const float vel[][3], int nCars, const float cars[][3],
                       float dt);
// AI racer `slot` (0..3)'s engine (EAXAITunerCar::Initialize): loads its class / level's banks when
// the player's are not the same. Then each frame its RPM, max RPM, throttle 0..1 and position.
void ugengine_ai_start(const char* gameDir, int slot, const u8* cti, const u8* spec);
void ugengine_ai_set(int slot, float rpm, float maxRpm, float throttle, const float pos[3]);

// Silences the engine bus (the pause menu), or gives it back; muting also ends the traffic's
// horns and drive-bys and holds new ones until unmuted.
void ugengine_mute(bool mute);

// The race's clock in seconds (Race +0x14), for MixUpdate's stopped mix (mixmgr.h).
void ugengine_race_time(float secs);
// The race coordinator's PostRace (8): the tuner classes' AdjustVolume gives 0 (the engines, the
// shifting, the nitrous, the turbo, the skids, the road noise).
void ugengine_post_race(bool on);
// MixUpdate 0x801427f4: mix type 7 while the player's zone (Player +0x60) is 6 or 7, the jump
// camera (jumpcam.c).
void ugengine_jump_zone(int zone);
// SFXMessage 5 (BottomOutPlay 0x8013b600): racer `car` (0 the player, 1.. the opponents' slots + 1)
// bottomed out at TriggerCarTerrainEffects' BOTTOM_OUT intensity (0..1).
void ugengine_bottom_out(int car, float intensity);
// The player's front suspensions over their bump stops (BottomOutUpdate's jump landing): wheel 0
// over the front axle's, wheel 1 over the rear axle's (retail's loop steps the info by axle).
void ugengine_fx_susp(const float ratio[2]);
